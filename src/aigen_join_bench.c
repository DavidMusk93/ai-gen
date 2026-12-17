/* Join harness: load two tables, run the reference pipeline, time it.
 *
 * The generated kernel for joins is the next milestone; this driver exists so the
 * pipeline stage that *is* implemented -- plan validation, the hash join, the
 * answer digest -- is measured and gated now, against DuckDB, on the same data.
 * It also fixes the ABI the generated kernel will have to satisfy.
 */

#include "aigen_join.h"

#include <llvm-c/Core.h>

#include <stdio.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "aigen_join_codegen.h"
#include "jitkit.h"
#include "jitkit_ir.h"

/* The lane resolves only published symbols; LLVM lowers clears to memset. */
static void publish_runtime_symbols(jitkit_engine *engine, char *err,
                                    size_t errlen) {
  (void)jitkit_add_host_symbol(engine, "memset", (void *)&memset, err, errlen);
  (void)jitkit_add_host_symbol(engine, "memcpy", (void *)&memcpy, err, errlen);
}

static uint64_t now_ns(void) {
  struct timespec value;
  clock_gettime(CLOCK_MONOTONIC, &value);
  return (uint64_t)value.tv_sec * 1000000000ull + (uint64_t)value.tv_nsec;
}

static int compare_join_groups(const void *left, const void *right) {
  const aigen_join_group *a = left;
  const aigen_join_group *b = right;
  if (a->key < b->key)
    return -1;
  if (a->key > b->key)
    return 1;
  return 0;
}

/* What this run will allocate, printed before it allocates: the previous version
 * of this harness died in swap on SF1 because nobody had done that arithmetic. */
static size_t byte_budget(uint32_t capacity) {
  return (size_t)capacity *
         (sizeof(aigen_join_group) * 3 + sizeof(uint32_t) +
          AIGEN_JOIN_MAX_AGGS * sizeof(double) + sizeof(uint64_t) +
          AIGEN_JOIN_MAX_CARRIED * sizeof(int32_t));
}

static int cmp_u64(const void *left, const void *right) {
  const uint64_t a = *(const uint64_t *)left;
  const uint64_t b = *(const uint64_t *)right;
  return a < b ? -1 : (a > b ? 1 : 0);
}

/* TPC-H Q3: orders joined with lineitem on orderkey, an order-date bound on the
 * build side, a ship-date bound on the probe side, revenue grouped by order. */
static aigen_join_plan q3_plan(uint32_t capacity) {
  static const aigen_expr discount = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_discount"};
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice"};
  static const aigen_expr one = {.kind = AIGEN_EXPR_CONST, .constant = 1.0};
  static aigen_expr minus_discount;
  static aigen_expr revenue;
  static aigen_join_plan plan;

  minus_discount.kind = AIGEN_EXPR_SUB;
  minus_discount.left = &one;
  minus_discount.right = &discount;
  revenue.kind = AIGEN_EXPR_MUL;
  revenue.left = &price;
  revenue.right = &minus_discount;

  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_orderkey";
  plan.build.predicates[0].column = "o_orderdate";
  plan.build.predicates[0].op = AIGEN_CMP_LT;
  plan.build.predicates[0].value_int = 9203; /* 1995-03-15 */
  plan.build.predicate_count = 1;
  plan.probe.key_column = "l_orderkey";
  plan.probe.predicates[0].column = "l_shipdate";
  plan.probe.predicates[0].op = AIGEN_CMP_GT;
  plan.probe.predicates[0].value_int = 9203;
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregates[1].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 2;
  plan.carried_columns[0] = "o_orderdate";
  plan.carried_columns[1] = "o_shippriority";
  plan.carried_count = 2;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  /* Measured to lose on this shape (feedback/0014): a runtime filter costs a
   * bitmap cache miss per probe row and saves a chain that is already ~1 step.
   * It stays selectable because the trade flips when the table is much larger. */
  plan.runtime_filter = 0;
  plan.bloom_bits = 1u << 23; /* 1 MiB: about 2.6% false positive at SF1 */
  return plan;
}

typedef struct {
  void (*kernel)(aigen_join_io *);
  aigen_join_io *io;
} BenchWorker;

static void *bench_worker_main(void *argument) {
  BenchWorker *worker = argument;
  worker->kernel(worker->io);
  return NULL;
}

/* Run the plan over `partitions` slices of the table, one thread each, with the
 * board's own key mask. Partitions share the input scan (each filters rows it
 * does not own) -- which is exactly the cost this measurement is meant to show. */
static void run_partitioned(void (*kernel)(aigen_join_io *),
                            aigen_join_io *prototype, uint32_t partitions,
                            aigen_join_io *ios, pthread_t *threads,
                            BenchWorker *workers) {
  uint32_t partition;
  if (partitions <= 1) {
    prototype->partition_count = 1;
    prototype->partition_index = 0;
    kernel(prototype);
    return;
  }
  for (partition = 0; partition < partitions; ++partition) {
    ios[partition] = *prototype;
    ios[partition].partition_count = partitions;
    ios[partition].partition_index = partition;
    /* prototype->table_capacity is already per-partition: the plan was compiled
     * with the divided capacity, so the generated mask matches the slice. */
    ios[partition].table_capacity = prototype->table_capacity;
    {
      const uint32_t per = prototype->table_capacity;
      ios[partition].keys = prototype->keys + (size_t)partition * per;
      ios[partition].sums =
          prototype->sums + (size_t)partition * per * AIGEN_JOIN_MAX_AGGS;
      ios[partition].counts = prototype->counts + (size_t)partition * per;
      ios[partition].carried =
          prototype->carried + (size_t)partition * per * AIGEN_JOIN_MAX_CARRIED;
    }
    workers[partition].kernel = kernel;
    workers[partition].io = &ios[partition];
    pthread_create(&threads[partition], NULL, bench_worker_main,
                   &workers[partition]);
  }
  for (partition = 0; partition < partitions; ++partition)
    pthread_join(threads[partition], NULL);
}

/* Declared in include/aigen_join.h. */
int aigen_join_grid(const aigen_join_plan *base_plan,
                    const aigen_join_layout *layout,
                    const aigen_dataset *build, const aigen_dataset *probe,
                    uint32_t capacity, uint32_t rounds,
                    const char *receipt_path);

int main(int argc, char **argv) {
  const char *build_path = NULL;
  const char *probe_path = NULL;
  int repeats = 5;
  uint32_t capacity = 1u << 20;
  uint32_t bloom_bits = 1u << 23;
  int runtime_filter = 0;
  int prefetch_distance = 0;

  aigen_dataset build;
  aigen_dataset probe;
  aigen_join_plan plan;
  aigen_join_layout layout;
  aigen_join_plan oracle_plan;
  aigen_join_group *groups;
  aigen_join_stats stats;
  aigen_join_group *copy;
  char err[512] = {0};
  char answer[512];
  uint64_t digest = 0;
  uint64_t *samples;
  uint64_t *kernel_samples;
  uint64_t phase_build_ns = 0;
  uint64_t phase_probe_ns = 0;
  int run;
  /* Kernel arm: caller-owned table and the io view of it. */
  uint32_t *keys;
  double *sums;
  uint64_t *counts;
  int32_t *carried;
  uint8_t *bloom;
  uint32_t partitions = 1;
  aigen_join_io partition_io[8];
  pthread_t partition_threads[8];
  BenchWorker partition_workers[8];
  uint64_t filter_off_ns = 0;
  uint64_t runtime_filtered = 0;
  aigen_join_io io;
  int mismatched_groups = 0;

  for (int index = 1; index < argc; ++index) {
    if (strcmp(argv[index], "--capacity") == 0 && index + 1 < argc)
      capacity = (uint32_t)strtoul(argv[++index], NULL, 10);
    else if (strcmp(argv[index], "--bloom-bits") == 0 && index + 1 < argc)
      bloom_bits = (uint32_t)strtoul(argv[++index], NULL, 10);
    else if (strcmp(argv[index], "--runtime-filter") == 0)
      runtime_filter = 1;
    else if (strcmp(argv[index], "--prefetch-distance") == 0 && index + 1 < argc)
      prefetch_distance = atoi(argv[++index]);
    else if (strcmp(argv[index], "--repeats") == 0 && index + 1 < argc)
      repeats = atoi(argv[++index]);
    else if (build_path == NULL)
      build_path = argv[index];
    else if (probe_path == NULL)
      probe_path = argv[index];
    else {
      fprintf(stderr, "unexpected argument: %s\n", argv[index]);
      return 2;
    }
  }
  if (build_path == NULL || probe_path == NULL) {
    fprintf(stderr,
            "usage: aigen_join_bench <build.aigen> <probe.aigen> "
            "[--capacity N] [--repeats N]\n");
    return 2;
  }

  if (aigen_dataset_open(build_path, &build, err, sizeof err) != AIGEN_OK ||
      aigen_dataset_open(probe_path, &probe, err, sizeof err) != AIGEN_OK) {
    fprintf(stderr, "dataset: %s\n", err);
    return 1;
  }
  if (getenv("JOIN_PARTITIONS") != NULL) {
    /* The partitioned arm in this file is NOT verified: at SF0.1 it reports
     * 72,620 mismatched groups against the reference, and at SF1 it does not
     * return. The verified partitioned measurement lives in the grid
     * (src/aigen_join_grid.c), so this path refuses instead of producing a
     * number nobody should trust. */
    fprintf(stderr,
            "JOIN_PARTITIONS is disabled here: the partitioned arm of this "
            "bench is unverified (see feedback/0023); measure partitions with "
            "JOIN_GRID_RECEIPT=... ./build/aigen_join_bench <orders> <items>\n");
    return 2;
  }
  if (0) {
    partitions = (uint32_t)strtoul(getenv("JOIN_PARTITIONS"), NULL, 10);
    if (partitions < 1 || partitions > 8 ||
        (partitions & (partitions - 1)) != 0) {
      fprintf(stderr, "JOIN_PARTITIONS must be a power of two in 1..8\n");
      return 2;
    }
  }
  plan = q3_plan(capacity / partitions);
  plan.partition_count = partitions;
  plan.bloom_bits = bloom_bits;
  plan.runtime_filter = runtime_filter;
  plan.prefetch_distance = prefetch_distance;
  plan.partition_count = 1;
  if (aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) !=
      AIGEN_OK) {
    fprintf(stderr, "plan: %s\n", err);
    aigen_dataset_close(&build);
    aigen_dataset_close(&probe);
    return 1;
  }

  fprintf(stderr, "join: capacity=%u, harness bytes~%zu MB\n", capacity,
          byte_budget(capacity) / (1024 * 1024));
  if (getenv("JOIN_GRID_RECEIPT") != NULL) {
    int status = aigen_join_grid(&plan, &layout, &build, &probe, capacity, 9,
                                 getenv("JOIN_GRID_RECEIPT"));
    aigen_dataset_close(&build);
    aigen_dataset_close(&probe);
    return status;
  }

  groups = calloc(capacity, sizeof *groups);
  copy = calloc(capacity, sizeof *copy);
  samples = calloc((size_t)repeats, sizeof *samples);
  kernel_samples = calloc((size_t)repeats, sizeof *kernel_samples);
  keys = calloc(capacity, sizeof *keys);
  sums = calloc((size_t)capacity * AIGEN_JOIN_MAX_AGGS, sizeof *sums);
  counts = calloc(capacity, sizeof *counts);
  carried = calloc((size_t)capacity * AIGEN_JOIN_MAX_CARRIED, sizeof *carried);
  bloom = calloc((size_t)plan.bloom_bits / 8, 1);
  if (groups == NULL || copy == NULL || samples == NULL ||
      kernel_samples == NULL || keys == NULL ||
      sums == NULL || counts == NULL || carried == NULL || bloom == NULL) {
    fprintf(stderr, "out of memory (capacity %u needs %zu bytes)\n", capacity,
            (size_t)capacity * (sizeof *groups + sizeof *copy));
    return 1;
  }

  /* The oracle is never partitioned: one table, full capacity, every key. */
  oracle_plan = plan;
  oracle_plan.table_capacity = capacity;
  oracle_plan.partition_count = 1;
  if (aigen_join_reference(&oracle_plan, &build, &probe, groups, &stats, err,
                           sizeof err) != AIGEN_OK) {
    fprintf(stderr, "reference: %s\n", err);
    return 1;
  }
  memcpy(copy, groups, capacity * sizeof *copy);
  digest = aigen_join_top_digest(copy, capacity, 10, answer, sizeof answer);
  fprintf(stderr, "reference answer: %s\n", answer);
  fprintf(stderr, "reference digest: %016llx\n", (unsigned long long)digest);
  fprintf(stderr, "filter: plan.runtime_filter=%d bloom_bits=%u filtered=%llu\n",
          plan.runtime_filter, plan.bloom_bits,
          (unsigned long long)stats.runtime_filtered);

  /* Reference timing first, so the JSON below reports both arms of the same run. */
  for (run = 0; run < repeats; ++run) {
    const uint64_t start = now_ns();
    memset(groups, 0, capacity * sizeof *groups);
    aigen_join_reference(&oracle_plan, &build, &probe, groups, &stats, err,
                         sizeof err);
    samples[run] = now_ns() - start;
  }
  qsort(samples, (size_t)repeats, sizeof *samples, cmp_u64);

  /* Kernel arm: compile the plan, run it, compare group by group. */
  {
    jitkit_config config;
    jitkit_engine *engine = NULL;
    LLVMContextRef context;
    LLVMModuleRef module;
    const char *generator_problem = NULL;
    void *entry = NULL;
    void (*kernel)(aigen_join_io *) = NULL;
    uint64_t kernel_digest = 0;
    char kernel_answer[512] = {0};
    jitkit_ledger ledger = {0};

    memset(&io, 0, sizeof io);
    io.build_rows = (int64_t)build.rows;
    io.probe_rows = (int64_t)probe.rows;
    io.build_key = aigen_column_bytes(&build, layout.build_key);
    io.probe_key = aigen_column_bytes(&probe, layout.probe_key);
    io.table_capacity = capacity / partitions;
    io.run_build = 1;
    io.run_probe = 1;
    io.bloom = bloom;
    io.bloom_bits = plan.bloom_bits;
    io.runtime_filter = plan.runtime_filter;
    io.keys = keys;
    io.sums = sums;
    io.counts = counts;
    io.carried = carried;
    for (size_t index = 0; index < layout.build_predicate_count; ++index)
      io.build_predicate_columns[index] =
          aigen_column_bytes(&build, layout.build_predicates[index]);
    for (size_t index = 0; index < layout.probe_predicate_count; ++index)
      io.probe_predicate_columns[index] =
          aigen_column_bytes(&probe, layout.probe_predicates[index]);
    for (size_t index = 0; index < layout.carried_count; ++index)
      io.carried_columns[index] =
          aigen_column_bytes(&build, layout.carried[index]);
    for (size_t index = 0; index < layout.probe_column_count; ++index)
      io.probe_columns[index] =
          aigen_column_bytes(&probe, layout.probe_columns[index]);

    memset(&config, 0, sizeof config);
    config.max_object_bytes = 4u << 20;
    config.opt_level = 3;
    if (jitkit_create(&config, &engine, err, sizeof err) != JITKIT_OK) {
      fprintf(stderr, "jitkit_create: %s\n", err);
      return 1;
    }
    publish_runtime_symbols(engine, err, sizeof err);
    context = LLVMContextCreate();
    module = aigen_join_codegen_build(&plan, &layout, context,
                                      &generator_problem);
    if (module == NULL) {
      fprintf(stderr, "join codegen: %s\n",
              generator_problem != NULL ? generator_problem : "unknown");
      return 1;
    }
    if (getenv("AIGEN_DUMP_IR") != NULL) {
      char *text = LLVMPrintModuleToString(module);
      fprintf(stderr, "%s\n", text);
      LLVMDisposeMessage(text);
    }
    if (jitkit_add_module(engine, module, err, sizeof err) != JITKIT_OK) {
      fprintf(stderr, "jitkit_add_module: %s\n", err);
      return 1;
    }
    LLVMDisposeModule(module);
    LLVMContextDispose(context);
    if (jitkit_lookup(engine, "aigen_join_kernel", &entry, err, sizeof err) !=
        JITKIT_OK) {
      fprintf(stderr, "jitkit_lookup: %s\n", err);
      return 1;
    }
    kernel = (void (*)(aigen_join_io *))entry;
    jitkit_ledger_read(engine, &ledger);

    memset(keys, 0, capacity * sizeof *keys);
    memset(counts, 0, capacity * sizeof *counts);
    memset(sums, 0, (size_t)capacity * AIGEN_JOIN_MAX_AGGS * sizeof *sums);
    run_partitioned(kernel, &io, partitions, partition_io, partition_threads,
                    partition_workers);

    /* Exactness: densify both sides, sort by key, merge-compare. A per-group
     * linear scan over the table is O(groups x capacity), which on SF1 is a
     * hang, not a gate. */
    {
      aigen_join_group *reference_dense;
      aigen_join_group *kernel_dense;
      size_t reference_count = 0;
      size_t kernel_count = 0;
      size_t left = 0;
      size_t right = 0;

      reference_dense = malloc((size_t)capacity * sizeof *reference_dense);
      kernel_dense = malloc((size_t)capacity * sizeof *kernel_dense);
      if (reference_dense == NULL || kernel_dense == NULL) {
        fprintf(stderr, "out of memory densifying %u groups\n", capacity);
        return 1;
      }
      for (size_t index = 0; index < capacity; ++index) {
        if (groups[index].key != 0)
          reference_dense[reference_count++] = groups[index];
        if (keys[index] == 0)
          continue;
        kernel_dense[kernel_count].key = (int32_t)keys[index];
        kernel_dense[kernel_count].count = counts[index];
        memcpy(kernel_dense[kernel_count].sums, &sums[index * AIGEN_JOIN_MAX_AGGS],
               sizeof kernel_dense[kernel_count].sums);
        memcpy(kernel_dense[kernel_count].carried,
               &carried[index * AIGEN_JOIN_MAX_CARRIED],
               sizeof kernel_dense[kernel_count].carried);
        kernel_count += 1;
      }
      qsort(reference_dense, reference_count, sizeof *reference_dense,
            compare_join_groups);
      qsort(kernel_dense, kernel_count, sizeof *kernel_dense,
            compare_join_groups);
      if (reference_count != kernel_count) {
        fprintf(stderr, "group count: reference %zu vs kernel %zu\n",
                reference_count, kernel_count);
        mismatched_groups = 1;
      }
      while (left < reference_count && right < kernel_count) {
        const aigen_join_group *expected = &reference_dense[left];
        const aigen_join_group *actual = &kernel_dense[right];
        if (expected->key < actual->key) {
          mismatched_groups += 1;
          left += 1;
          continue;
        }
        if (expected->key > actual->key) {
          mismatched_groups += 1;
          right += 1;
          continue;
        }
        if (expected->count != actual->count ||
            expected->carried[0] != actual->carried[0] ||
            expected->carried[1] != actual->carried[1] ||
            expected->sums[0] != actual->sums[0]) {
          mismatched_groups += 1;
          if (mismatched_groups < 4)
            fprintf(stderr,
                    "mismatch key %d: reference count=%llu sum=%.6f carried=%d "
                    "vs kernel count=%llu sum=%.6f carried=%d\n",
                    expected->key, (unsigned long long)expected->count,
                    expected->sums[0], expected->carried[0],
                    (unsigned long long)actual->count, actual->sums[0],
                    actual->carried[0]);
        }
        left += 1;
        right += 1;
      }
      if (left != reference_count || right != kernel_count)
        mismatched_groups += 1;
      free(reference_dense);
      free(kernel_dense);
    }
    {
      /* The digest only needs the top rows; dense + capacity-sized copy is what
       * aigen_join_top_digest expects, so hand it a temporary view. */
      aigen_join_group *copy_kernel = malloc((size_t)capacity * sizeof *copy_kernel);
      if (copy_kernel != NULL) {
        memset(copy_kernel, 0, (size_t)capacity * sizeof *copy_kernel);
        for (size_t index = 0; index < capacity; ++index) {
          if (keys[index] == 0)
            continue;
          copy_kernel[index].key = (int32_t)keys[index];
          copy_kernel[index].count = counts[index];
          memcpy(copy_kernel[index].sums, &sums[index * AIGEN_JOIN_MAX_AGGS],
                 sizeof copy_kernel[index].sums);
        }
        kernel_digest = aigen_join_top_digest(copy_kernel, capacity, 10,
                                              kernel_answer,
                                              sizeof kernel_answer);
        free(copy_kernel);
      }
    }

    for (run = 0; run < repeats; ++run) {
      const uint64_t start = now_ns();
      memset(keys, 0, capacity * sizeof *keys);
      memset(counts, 0, capacity * sizeof *counts);
      memset(sums, 0, (size_t)capacity * AIGEN_JOIN_MAX_AGGS * sizeof *sums);
      memset(bloom, 0, plan.bloom_bits / 8);
      run_partitioned(kernel, &io, partitions, partition_io, partition_threads,
                    partition_workers);
      kernel_samples[run] = now_ns() - start;
    }
    qsort(kernel_samples, (size_t)repeats, sizeof *kernel_samples, cmp_u64);

    /* Phase split with the same kernel: one flag per phase decides which loop
     * runs, so build-only and probe-only are the same generated code. */
    {
      memset(keys, 0, capacity * sizeof *keys);
      memset(counts, 0, capacity * sizeof *counts);
      memset(sums, 0, (size_t)capacity * AIGEN_JOIN_MAX_AGGS * sizeof *sums);
      io.run_build = 1;
      io.run_probe = 0;
      {
        const uint64_t start = now_ns();
        run_partitioned(kernel, &io, partitions, partition_io, partition_threads,
                    partition_workers);
        phase_build_ns = now_ns() - start;
      }
      io.run_build = 0;
      io.run_probe = 1;
      {
        const uint64_t start = now_ns();
        run_partitioned(kernel, &io, partitions, partition_io, partition_threads,
                    partition_workers);
        phase_probe_ns = now_ns() - start;
      }
      io.run_build = 1;
      io.run_probe = 1;
    }

    /* Runtime filter off: same kernel, one io flag, so the delta is the filter
     * and nothing else. */
    {
      uint64_t *without = calloc((size_t)repeats, sizeof *without);
      if (without != NULL) {
        io.runtime_filter = 0;
        for (run = 0; run < repeats; ++run) {
          const uint64_t start = now_ns();
          memset(keys, 0, capacity * sizeof *keys);
          memset(counts, 0, capacity * sizeof *counts);
          memset(sums, 0, (size_t)capacity * AIGEN_JOIN_MAX_AGGS * sizeof *sums);
          run_partitioned(kernel, &io, partitions, partition_io, partition_threads,
                    partition_workers);
          without[run] = now_ns() - start;
        }
        qsort(without, (size_t)repeats, sizeof *without, cmp_u64);
        filter_off_ns = without[repeats / 2];
        free(without);
        io.runtime_filter = plan.runtime_filter;
      }
    }
    runtime_filtered = stats.runtime_filtered;

    printf("{\"schema\":1,\"query\":\"q3\",\"build_rows\":%llu,"
           "\"probe_rows\":%llu,\"capacity\":%u,\"groups\":%llu,"
           "\"joined_rows\":%llu,\"reference_median_ns\":%llu,"
           "\"kernel_median_ns\":%llu,\"kernel_best_ns\":%llu,"
           "\"kernel_digest\":\"%016llx\",\"kernel_answer\":\"%s\","
           "\"mismatched_groups\":%d,\"object_bytes\":%llu,"
           "\"compile_cpu_ns\":%llu,\"phase_build_ns\":%llu,"
           "\"phase_probe_ns\":%llu,\"probe_attempts\":%llu,"
           "\"probe_steps\":%llu,\"build_attempts\":%llu,"
           "\"build_steps\":%llu,\"runtime_filtered\":%llu,"
           "\"kernel_filter_off_ns\":%llu,\"bloom_bits\":%u,"
           "\"arm\":\"kernel\"}\n",
           (unsigned long long)build.rows, (unsigned long long)probe.rows,
           capacity, (unsigned long long)stats.groups,
           (unsigned long long)stats.joined_rows,
           (unsigned long long)samples[repeats / 2],
           (unsigned long long)kernel_samples[repeats / 2],
           (unsigned long long)kernel_samples[0],
           (unsigned long long)kernel_digest, kernel_answer, mismatched_groups,
           (unsigned long long)ledger.generated_bytes,
           (unsigned long long)ledger.compile_cpu_ns,
           (unsigned long long)phase_build_ns,
           (unsigned long long)phase_probe_ns,
           (unsigned long long)stats.probe_attempts,
           (unsigned long long)stats.probe_steps,
           (unsigned long long)stats.build_attempts,
           (unsigned long long)stats.build_steps,
           (unsigned long long)runtime_filtered,
           (unsigned long long)filter_off_ns, plan.bloom_bits);
    fprintf(stderr,
            "join kernel: median=%.2f ms object=%llu B compile=%.1f ms "
            "mismatched_groups=%d\n",
            (double)kernel_samples[repeats / 2] / 1e6,
            (unsigned long long)ledger.generated_bytes,
            (double)ledger.compile_cpu_ns / 1e6, mismatched_groups);
    jitkit_destroy(engine, NULL, err, sizeof err);
  }

  fprintf(stderr,
          "join: build=%llu probe=%llu groups=%llu joined=%llu median=%.2f ms\n",
          (unsigned long long)build.rows, (unsigned long long)probe.rows,
          (unsigned long long)stats.groups,
          (unsigned long long)stats.joined_rows,
          (double)samples[repeats / 2] / 1e6);

  free(groups);
  free(copy);
  free(samples);
  free(kernel_samples);
  free(keys);
  free(sums);
  free(counts);
  free(carried);
  free(bloom);
  aigen_dataset_close(&build);
  aigen_dataset_close(&probe);
  return 0;
}
