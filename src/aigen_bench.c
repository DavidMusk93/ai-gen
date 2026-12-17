/* Benchmark harness: load, generate, compile, verify, time.
 *
 * Flow:
 *   dataset -> plan validation -> column layout
 *           -> reference aggregation (the oracle, timed once)
 *           -> LLVM module -> jitkit lane -> kernel pointer
 *           -> result comparison (must match the oracle)
 *           -> K timed kernel runs (same buffers, same process)
 *
 * Everything is reported as one JSON line so a comparison script can read it
 * without parsing prose, plus a short human summary on stderr.
 */

#include "aigen.h"

#include <llvm-c/Core.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <time.h>

#include "aigen_codegen.h"
#include "aigen_kernel.h"
#include "aigen_plans.h"
#include "jitkit.h"
#include "jitkit_ir.h"

/* The lane resolves only published symbols. LLVM lowers a block-wide clear to a
 * memset call, so the runtime surface the generated code needs includes it. */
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

static void usage(void) {
  fprintf(stderr,
          "usage: aigen_bench <dataset> [repeats] [--opt N] [--plan NAME] "
          "[--strategy NAME]\n"
          "  dataset   columnar file produced by scripts/export_tpch.py\n"
          "  repeats   timed kernel runs (default 7)\n"
          "  --opt N   jitkit optimization level 0..3 (default 3)\n"
          "  --plan    q1 | q1x | q1_noavg (default q1)\n"
          "  --strategy scalar | branchless | unroll4 (default scalar)\n");
}

/* Compare the generated result with the oracle. Floats are compared with a
 * relative tolerance because the two summations are allowed to be reassociated
 * by the optimizer at O2/O3, and a tolerance that hides a wrong row would be
 * caught by the count/group fields, which are exact. */
static int compare_results(const aigen_result *oracle, const aigen_result *jit,
                           double tolerance) {
  if (aigen_result_close(oracle, jit, tolerance))
    return 1;
  uint32_t index;
  size_t slot;
  if (oracle->group_count != jit->group_count ||
      oracle->grouped_rows != jit->grouped_rows)
    return 0;
  for (index = 0; index < oracle->group_count; ++index) {
    if (oracle->rows[index].group != jit->rows[index].group ||
        oracle->rows[index].count != jit->rows[index].count)
      return 0;
    for (slot = 0; slot < AIGEN_MAX_AGGREGATES; ++slot) {
      const double a = oracle->rows[index].sums[slot];
      const double b = jit->rows[index].sums[slot];
      const double scale = fabs(a) > fabs(b) ? fabs(a) : fabs(b);
      if (fabs(a - b) > tolerance * (scale > 0.0 ? scale : 1.0))
        return 0;
    }
  }
  return 1;
}

/* Result from the kernel's io struct, restricted to the observed groups. */
static void result_from_io(const aigen_kernel_io *io, const aigen_plan *plan,
                           aigen_result *out) {
  uint32_t group;
  uint32_t write = 0;
  memset(out, 0, sizeof *out);
  for (group = 0; group < plan->group_capacity; ++group) {
    size_t slot;
    if (io->seen[group] == 0)
      continue;
    out->rows[write].group = group;
    out->rows[write].key =
        aigen_strategy_is_hash(plan->strategy) ? io->keys[group] : group;
    out->rows[write].count = io->counts[group];
    out->grouped_rows += io->counts[group];
    for (slot = 0; slot < AIGEN_MAX_AGGREGATES; ++slot)
      out->rows[write].sums[slot] = io->sums[group][slot];
    write += 1;
  }
  out->group_count = write;
  /* Open-domain tables return groups in probe order; sort by key so the digest
   * and the comparison do not depend on table layout. A closed-domain result is
   * already in key order, and its group field is the declared index. */
  if (aigen_strategy_is_hash(plan->strategy)) {
    uint32_t left;
    for (left = 0; left + 1 < out->group_count; ++left) {
      uint32_t right;
      for (right = left + 1; right < out->group_count; ++right)
        if (out->rows[right].key < out->rows[left].key) {
          aigen_group_result swap = out->rows[left];
          out->rows[left] = out->rows[right];
          out->rows[right] = swap;
        }
    }
    /* Canonical numbering: after sorting by key, the row index is the group. */
    {
      uint32_t row_index;
      for (row_index = 0; row_index < out->group_count; ++row_index)
        out->rows[row_index].group = row_index;
    }
  }
}

static int cmp_u64(const void *a, const void *b) {
  const uint64_t x = *(const uint64_t *)a;
  const uint64_t y = *(const uint64_t *)b;
  return x < y ? -1 : (x > y ? 1 : 0);
}

int main(int argc, char **argv) {
  const char *dataset_path = NULL;
  int repeats = 7;
  int opt_level = 3;
  int argument;
  aigen_dataset dataset;
  aigen_plan plan;
  aigen_plan_kind plan_kind = AIGEN_PLAN_Q1;
  aigen_strategy strategy = AIGEN_STRATEGY_SCALAR;
  aigen_column_layout layout;
  aigen_result oracle;
  aigen_result jitted;
  aigen_kernel_io io;
  aigen_block_bounds bounds[AIGEN_MAX_COLUMNS];
  size_t bounds_used = 0;
  jitkit_config config;
  jitkit_engine *engine = NULL;
  jitkit_ledger ledger;
  LLVMContextRef context;
  LLVMModuleRef module;
  aigen_kernel_fn kernel = NULL;
  const char *generator_problem = NULL;
  char err[512] = {0};
  uint64_t *samples;
  uint64_t reference_ns = 0;
  uint64_t column_bytes = 0;
  size_t index;
  int run;
  int status = 0;

  for (argument = 1; argument < argc; ++argument) {
    if (strcmp(argv[argument], "--opt") == 0 && argument + 1 < argc) {
      opt_level = atoi(argv[++argument]);
    } else if (strcmp(argv[argument], "--plan") == 0 && argument + 1 < argc) {
      ++argument;
      if (!aigen_plan_kind_parse(argv[argument], &plan_kind)) {
        fprintf(stderr, "unknown plan: %s\n", argv[argument]);
        return 2;
      }
    } else if (strcmp(argv[argument], "--strategy") == 0 &&
               argument + 1 < argc) {
      if (!aigen_strategy_parse(argv[++argument], &strategy)) {
        fprintf(stderr, "unknown strategy: %s\n", argv[argument]);
        return 2;
      }
    } else if (argv[argument][0] == '-') {
      usage();
      return 2;
    } else if (dataset_path == NULL) {
      dataset_path = argv[argument];
    } else {
      repeats = atoi(argv[argument]);
    }
  }
  if (dataset_path == NULL) {
    usage();
    return 2;
  }
  if (opt_level < 0 || opt_level > 3)
    opt_level = 3;
  if (repeats < 1)
    repeats = 1;

  if (aigen_dataset_open(dataset_path, &dataset, err, sizeof err) != AIGEN_OK) {
    fprintf(stderr, "dataset: %s\n", err);
    return 1;
  }
  plan = aigen_plan_build(plan_kind);
  plan.strategy = strategy;
  /* Measurement knob: force block pruning on or off for any plan, so its value
   * can be priced without inventing a second plan kind per query. */
  if (getenv("AIGEN_BLOCK_SKIP") != NULL)
    plan.block_skip = atoi(getenv("AIGEN_BLOCK_SKIP")) != 0;
  if (aigen_plan_validate(&plan, &dataset, &layout, err, sizeof err) !=
      AIGEN_OK) {
    fprintf(stderr, "plan: %s\n", err);
    aigen_dataset_close(&dataset);
    return 1;
  }
  for (index = 0; index < layout.count; ++index)
    column_bytes += layout.columns[index]->bytes;

  {
    const uint64_t start = now_ns();
    if (aigen_reference_run(&plan, &dataset, &oracle, err, sizeof err) !=
        AIGEN_OK) {
      fprintf(stderr, "reference: %s\n", err);
      aigen_dataset_close(&dataset);
      return 1;
    }
    reference_ns = now_ns() - start;
  }

  /* Compile the plan. */
  memset(&config, 0, sizeof config);
  config.max_object_bytes = 4u << 20;
  config.opt_level = opt_level;
  if (jitkit_create(&config, &engine, err, sizeof err) != JITKIT_OK) {
    fprintf(stderr, "jitkit_create: %s\n", err);
    aigen_dataset_close(&dataset);
    return 1;
  }
  publish_runtime_symbols(engine, err, sizeof err);
  context = LLVMContextCreate();
  module = aigen_codegen_build(&plan, &layout, context, &generator_problem);
  if (module == NULL) {
    fprintf(stderr, "codegen: %s\n",
            generator_problem != NULL ? generator_problem : "unknown");
    jitkit_destroy(engine, NULL, err, sizeof err);
    LLVMContextDispose(context);
    aigen_dataset_close(&dataset);
    return 1;
  }
  if (getenv("AIGEN_DUMP_IR") != NULL) {
    char *text = LLVMPrintModuleToString(module);
    fprintf(stderr, "%s\n", text);
    LLVMDisposeMessage(text);
  }
  if (jitkit_add_module(engine, module, err, sizeof err) != JITKIT_OK) {
    fprintf(stderr, "jitkit_add_module: %s\n", err);
    LLVMDisposeModule(module);
    LLVMContextDispose(context);
    jitkit_destroy(engine, NULL, err, sizeof err);
    aigen_dataset_close(&dataset);
    return 1;
  }
  LLVMDisposeModule(module);
  LLVMContextDispose(context);

  {
    void *entry = NULL;
    if (jitkit_lookup(engine, "aigen_kernel", &entry, err, sizeof err) !=
        JITKIT_OK) {
      fprintf(stderr, "jitkit_lookup: %s\n", err);
      jitkit_destroy(engine, NULL, err, sizeof err);
      aigen_dataset_close(&dataset);
      return 1;
    }
    kernel = (aigen_kernel_fn)entry;
  }
  memset(&ledger, 0, sizeof ledger);
  jitkit_ledger_read(engine, &ledger);

  /* One untimed run to check the kernel against the oracle. */
  memset(&io, 0, sizeof io);
  io.rows = (int64_t)dataset.rows;
  io.column_count = (int32_t)layout.count;
  for (index = 0; index < layout.count; ++index)
    io.columns[index] = aigen_column_bytes(&dataset, layout.columns[index]);
  /* Block bounds are part of the load, not the measurement: the timed region
   * only reads them. */
  memset(bounds, 0, sizeof bounds);
  io.block_size = 1024;
  for (index = 0; index < layout.predicate_count; ++index) {
    if (aigen_dataset_block_bounds(&dataset, layout.columns[index],
                                   (size_t)io.block_size,
                                   &bounds[bounds_used])) {
      io.block_mins[index] = bounds[bounds_used].mins;
      io.block_maxs[index] = bounds[bounds_used].maxs;
      io.block_count = (int64_t)bounds[bounds_used].block_count;
      bounds_used += 1;
    }
  }
  kernel(&io);
  result_from_io(&io, &plan, &jitted);
  if (getenv("AIGEN_DEBUG") != NULL) {
    uint32_t group;
    for (group = 0; group < plan.group_capacity; ++group)
      if (io.seen[group] != 0)
        fprintf(stderr,
                "debug io slot %u seen=%u key=%u count=%llu sum0=%.4f\n",
                group, io.seen[group], io.keys[group],
                (unsigned long long)io.counts[group], io.sums[group][0]);
    for (group = 0; group < oracle.group_count; ++group)
      fprintf(stderr, "debug oracle group %u count=%llu sum0=%.4f\n",
              oracle.rows[group].group,
              (unsigned long long)oracle.rows[group].count,
              oracle.rows[group].sums[0]);
  }
  if (!compare_results(&oracle, &jitted, 1e-9)) {
    uint32_t mismatch_index;
    fprintf(stderr,
            "MISMATCH: oracle groups=%u rows=%llu, kernel groups=%u rows=%llu\n",
            oracle.group_count, (unsigned long long)oracle.grouped_rows,
            jitted.group_count, (unsigned long long)jitted.grouped_rows);
    for (mismatch_index = 0;
         mismatch_index < oracle.group_count &&
         mismatch_index < jitted.group_count; ++mismatch_index) {
      const aigen_group_result *left = &oracle.rows[mismatch_index];
      const aigen_group_result *right = &jitted.rows[mismatch_index];
      if (left->group != right->group || left->key != right->key ||
          left->count != right->count ||
          left->sums[0] != right->sums[0] ||
          left->sums[1] != right->sums[1]) {
        fprintf(stderr,
                "  row %u: oracle group=%u key=%u count=%llu sums=[%.3f,%.3f] "
                "vs kernel group=%u key=%u count=%llu sums=[%.3f,%.3f]\n",
                mismatch_index, left->group, left->key,
                (unsigned long long)left->count, left->sums[0], left->sums[1],
                right->group, right->key,
                (unsigned long long)right->count, right->sums[0],
                right->sums[1]);
        break;
      }
    }
    jitkit_destroy(engine, NULL, err, sizeof err);
    aigen_dataset_close(&dataset);
    return 3;
  }

  samples = calloc((size_t)repeats, sizeof *samples);
  if (samples == NULL) {
    fprintf(stderr, "out of memory\n");
    jitkit_destroy(engine, NULL, err, sizeof err);
    aigen_dataset_close(&dataset);
    return 1;
  }
  for (run = 0; run < repeats; ++run) {
    const uint64_t start = now_ns();
    kernel(&io);
    samples[run] = now_ns() - start;
  }
  qsort(samples, (size_t)repeats, sizeof *samples, cmp_u64);

  {
    const uint64_t best = samples[0];
    const uint64_t median = samples[repeats / 2];
    const double ns_per_row = (double)median / (double)dataset.rows;
    const double rows_per_second =
        (double)dataset.rows * 1e9 / (double)(median > 0 ? median : 1);
    const double input_gb_per_second =
        (double)column_bytes * 1e9 / (double)(median > 0 ? median : 1) / 1e9;

    printf("{\"schema\":1,\"plan\":\"%s\",\"strategy\":\"%s\","
           "\"opt_level\":%d,\"rows\":%llu,\"reference_ns\":%llu,"
           "\"columns\":%zu,\"input_bytes\":%llu,"
           "\"best_ns\":%llu,\"median_ns\":%llu,\"ns_per_row\":%.4f,"
           "\"rows_per_second\":%.1f,\"input_gb_per_second\":%.3f,"
           "\"aggregates\":%zu,"
           "\"group_count\":%u,\"grouped_rows\":%llu,"
           "\"digest\":\"%016llx\",\"object_bytes\":%llu,"
           "\"compile_cpu_ns\":%llu,\"mapping_live\":%llu,\"groups\":[",
           aigen_plan_kind_name(plan_kind), aigen_strategy_name(plan.strategy),
           opt_level,
           (unsigned long long)dataset.rows, (unsigned long long)reference_ns,
           layout.count,
           (unsigned long long)column_bytes, (unsigned long long)best,
           (unsigned long long)median, ns_per_row, rows_per_second,
           input_gb_per_second, plan.aggregate_count, jitted.group_count,
           (unsigned long long)jitted.grouped_rows,
           (unsigned long long)aigen_result_digest(&jitted),
           (unsigned long long)ledger.generated_bytes,
           (unsigned long long)ledger.compile_cpu_ns,
           (unsigned long long)ledger.mapping_live);
    for (index = 0; index < jitted.group_count; ++index) {
      size_t slot;
      printf("%s{\"group\":%u,\"count\":%llu,\"sums\":[", index == 0 ? "" : ",",
             jitted.rows[index].group,
             (unsigned long long)jitted.rows[index].count);
      for (slot = 0; slot < AIGEN_MAX_AGGREGATES; ++slot)
        printf("%s%.17g", slot == 0 ? "" : ",", jitted.rows[index].sums[slot]);
      printf("]}");
    }
    printf("]}\n");
    fprintf(stderr,
            "aigen: %s rows=%llu opt=O%d median=%.3f ms (%.3f ns/row, "
            "%.2f GB/s input) compile=%.1f ms object=%llu B groups=%u\n",
            dataset_path, (unsigned long long)dataset.rows, opt_level,
            (double)median / 1e6, ns_per_row, input_gb_per_second,
            (double)ledger.compile_cpu_ns / 1e6,
            (unsigned long long)ledger.generated_bytes, jitted.group_count);
    for (index = 0; index < jitted.group_count; ++index) {
      fprintf(stderr, "  group %u: count=%llu sum_qty=%.4f sum_charge=%.4f\n",
              jitted.rows[index].group,
              (unsigned long long)jitted.rows[index].count,
              jitted.rows[index].sums[0], jitted.rows[index].sums[3]);
    }
  }

  free(samples);
  {
    jitkit_ledger final_counts;
    memset(&final_counts, 0, sizeof final_counts);
    if (jitkit_destroy(engine, &final_counts, err, sizeof err) != JITKIT_OK) {
      fprintf(stderr, "jitkit_destroy: %s\n", err);
      status = 1;
    }
  }
  if (getenv("AIGEN_BLOCK_STATS") != NULL) {
    size_t predicate_index;
    aigen_block_bounds first_bounds;
    int have_bounds = 0;
    for (predicate_index = 0; predicate_index < layout.predicate_count;
         ++predicate_index) {
      aigen_block_selectivity stats;
      if (aigen_block_selectivity_of(&dataset, layout.columns[predicate_index],
                                     &plan.predicates[predicate_index],
                                     (size_t)io.block_size, &stats))
        fprintf(stderr, "block-stats %s %s: %zu of %zu blocks (%.1f%%)\n",
                layout.columns[predicate_index]->name,
                aigen_comparison_name(plan.predicates[predicate_index].op),
                stats.blocks_may_match, stats.blocks,
                stats.blocks ? 100.0 * (double)stats.blocks_may_match /
                                   (double)stats.blocks
                             : 0.0);
    }
    /* The conjunction is what the kernel evaluates: a predicate that passes
     * every block on its own can still be neutralised by its partner. */
    if (layout.predicate_count > 0 &&
        aigen_dataset_block_bounds(&dataset, layout.columns[0],
                                   (size_t)io.block_size, &first_bounds)) {
      size_t block;
      size_t pass = 0;
      have_bounds = 1;
      for (block = 0; block < first_bounds.block_count; ++block) {
        int may = 1;
        size_t predicate_index;
        for (predicate_index = 0; predicate_index < layout.predicate_count;
             ++predicate_index) {
          aigen_block_bounds bounds;
          if (!aigen_dataset_block_bounds(&dataset,
                                          layout.columns[predicate_index],
                                          (size_t)io.block_size, &bounds))
            continue;
          if (layout.columns[predicate_index]->type == AIGEN_TYPE_F64) {
            const double low = ((const double *)bounds.mins)[block];
            const double high = ((const double *)bounds.maxs)[block];
            const double bound = plan.predicates[predicate_index].value_f64;
            switch (plan.predicates[predicate_index].op) {
            case AIGEN_CMP_LE:
              may = may && low <= bound;
              break;
            case AIGEN_CMP_LT:
              may = may && low < bound;
              break;
            case AIGEN_CMP_GE:
              may = may && high >= bound;
              break;
            case AIGEN_CMP_GT:
              may = may && high > bound;
              break;
            default:
              may = may && high >= bound && low <= bound;
              break;
            }
          } else {
            const int32_t low = ((const int32_t *)bounds.mins)[block];
            const int32_t high = ((const int32_t *)bounds.maxs)[block];
            const int64_t bound = plan.predicates[predicate_index].value_int;
            switch (plan.predicates[predicate_index].op) {
            case AIGEN_CMP_LE:
              may = may && (int64_t)low <= bound;
              break;
            case AIGEN_CMP_LT:
              may = may && (int64_t)low < bound;
              break;
            case AIGEN_CMP_GE:
              may = may && (int64_t)high >= bound;
              break;
            case AIGEN_CMP_GT:
              may = may && (int64_t)high > bound;
              break;
            default:
              may = may && (int64_t)high >= bound && (int64_t)low <= bound;
              break;
            }
          }
          aigen_block_bounds_free(&bounds);
          if (!may)
            break;
        }
        if (may)
          pass += 1;
      }
      fprintf(stderr, "block-stats conjunction: %zu of %zu blocks (%.1f%%)\n",
              pass, first_bounds.block_count,
              first_bounds.block_count
                  ? 100.0 * (double)pass / (double)first_bounds.block_count
                  : 0.0);
    }
    if (have_bounds)
      aigen_block_bounds_free(&first_bounds);
  }
  for (index = 0; index < bounds_used; ++index)
    aigen_block_bounds_free(&bounds[index]);
  aigen_dataset_close(&dataset);
  return status;
}
