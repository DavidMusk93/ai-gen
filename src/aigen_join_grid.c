/* Join candidate grid: the measurement discipline the join was missing.
 *
 * Candidates vary one thing at a time. Rounds are paired: each round visits every
 * candidate once, forward on even rounds and reversed on odd, so machine drift
 * lands on all of them. The receipt uses the same schema as `aigen_autobench`, so
 * `scripts/auto_plan.py` decides -- this file measures, it does not choose.
 */

#include "aigen_join.h"

#include <llvm-c/Core.h>

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "aigen_join_codegen.h"
#include "jitkit.h"
#include "jitkit_ir.h"

#define GRID_CANDIDATES 93
#define GRID_ROUNDS 21

typedef struct {
  const char *name;
  int runtime_filter; /* -1 selects from admitted cardinality/load score */
  int prefetch_distance;
  uint32_t partitions;
  int batch;
  int split_scan; /* diagnostic: scan a disjoint row range (wrong results) */
  int private_tables; /* one full table per worker, merged afterwards */
  int phases_split;   /* one shared table, build and probe as separate phases */
  int serial_only;    /* shared-table build races: exact only with one builder */
  int slot_partition; /* S6: contiguous slot ranges, probing confined to one */
  int compact_sums;   /* pack the plan's aggregates into the probe stride */
  int depth_one;      /* diagnostic: no chain walk, results wrong by construction */
  int predicate_range; /* S7: skip the rows the probe predicate provably rejects */
  int epoch_reset;     /* clear the table with an epoch counter, not a memset */
  int fused_clear;     /* let the count phase clear, so rounds skip the memset */
  int build_prefetch;  /* build-side prefetch distance (0 = off) */
  int build_seq;       /* diagnostic: sequential build slots, wrong by construction */
  int low_hash;        /* slot = key & mask: sequential build, different probe spread */
  int compact_counts; /* validated whole-input bound permits uint32_t counts */
  int buffered_build; /* one-pass per-bucket keys and original-row buffers */
  int defer_build_count; /* count after the build barrier, when probe finishes */
  int blocked_bloom;   /* one 64-bit bloom word carries both bits per key */
  int hoist_pointers;  /* load immutable io pointers once at entry */
  int block_predicate; /* branchless 16-row probe predicate mask */
  int sorted_merge;    /* ordered two-pointer merge join, dense output */
  int two_level;       /* ClickHouse-style 256-bucket two-level hash table */
  int bitmap_filter;   /* dense-domain static bitmap runtime filter */
  int granule_filter;  /* block-level build-key range pruning on sorted probe */
  int merge_clean;     /* sorted merge cleanup: no key-zero branch, skip dead zero stores */
  int build_mask;      /* sorted merge build predicate 32-row mask compaction */
  int build_mask_fast; /* bounds-free full-block build mask lowering */
  int match_mask;      /* sorted merge match-run 8-lane mask compaction */
  int skip_mask;       /* sorted merge skip-run 8-lane mask compaction */
  int native_target;   /* compile join kernel for host CPU and features */
  int wide_skip;       /* 16-lane skip-run mask compaction */
  int fused_skip_match; /* reuse wide skip keys for match equality mask */
  int build_mask_vec;   /* two 16-lane i32 compares for the 32-row build mask */
  int block_pass_buffer; /* prefetch and aggregate fused pass groups at block end */
  int probe_skip_block; /* sorted-merge scalar skip block rows (0 = off) */
  int semi_filter_vec; /* runtime-dispatched SIMD semi membership helper */
  int probe_skip_binary; /* branchless binary tail inside skip block */
  int match_prefetch; /* prefetch probe predicate columns at stopped block */
  int defer_group_accum; /* keep per-group sums/counts in registers until group end */
  /* (capacity is a knob, not a candidate: it is measured by running the grid at a
   * different --capacity, so every arm sees the same table size.) */
  /* (no "skip the predicate" diagnostic: it measured 93.05 ms against 57.47 ms
   * because dropping the predicate also doubles the table probes, so the number
   * cannot isolate the predicate's cost -- feedback/0037.) */
} GridSpec;

/* One worker per partition: the kernel reads its partition index from the io it
 * is handed, so a single compiled module serves every partition. */
typedef struct {
  void (*kernel)(aigen_join_io *);
  aigen_join_io *io;
} GridWorker;

typedef struct {
  GridSpec spec;
  jitkit_engine *engine;
  void (*kernel)(aigen_join_io *);
  aigen_join_io io[8];
  pthread_t threads[8];
  uint32_t *keys;
  double *sums;
  uint64_t *counts;
  uint32_t *counts32;
  int32_t *carried;
  size_t tables;
  uint32_t sums_stride;
  uint32_t *epochs;
  int64_t epoch;
  uint32_t capacity;
  int64_t range_start;
  int monotone;
  uint32_t per_table_capacity;
  uint8_t *bloom;
  uint64_t samples[GRID_ROUNDS];
  uint32_t sample_count;
  uint64_t median_ns;
  uint64_t best_ns;
  double relative_mad;
  int eligible;
  int exact;
  uint64_t digest;
  uint64_t object_bytes;
  uint64_t compile_cpu_ns;
  size_t aggregate_count;
  uint64_t expected_groups;
  int clear_after_run;
  int audit_before_clear;
  int protocol_failed;
  int runtime_filter_effective;
  char rejection[128];
  char answer[512];
} GridCandidate;

static uint64_t now_ns(void) {
  struct timespec value;
  clock_gettime(CLOCK_MONOTONIC, &value);
  return (uint64_t)value.tv_sec * 1000000000ull + (uint64_t)value.tv_nsec;
}

static int cmp_u64(const void *left, const void *right) {
  const uint64_t a = *(const uint64_t *)left;
  const uint64_t b = *(const uint64_t *)right;
  return a < b ? -1 : (a > b ? 1 : 0);
}

static double median_of(const uint64_t *values, uint32_t count) {
  if (count == 0)
    return 0.0;
  if (count % 2 == 1)
    return (double)values[count / 2];
  return 0.5 * ((double)values[count / 2 - 1] + (double)values[count / 2]);
}

static void publish_runtime_symbols(jitkit_engine *engine, char *err,
                                    size_t errlen) {
  (void)jitkit_add_host_symbol(engine, "memset", (void *)&memset, err, errlen);
  (void)jitkit_add_host_symbol(engine, "memcpy", (void *)&memcpy, err, errlen);
  (void)jitkit_add_host_symbol(engine, "aigen_semi_filter_mask32",
                               (void *)&aigen_semi_filter_mask32, err,
                               errlen);
}

/* Key order. `compare_groups` orders by aggregate value and is only for digests,
 * so it must not be used to merge or compare group sets. */
static int compare_keys(const void *left, const void *right) {
  const aigen_join_group *a = left;
  const aigen_join_group *b = right;
  if (a->key < b->key)
    return -1;
  if (a->key > b->key)
    return 1;
  return 0;
}


static void *worker_main(void *argument) {
  GridWorker *worker = argument;
  worker->kernel(worker->io);
  return NULL;
}

/* Run every partition, in threads when there is more than one. Wall-clock time
 * is what a system-level comparison measures, so threads are joined before the
 * timer stops. */
/* Thread entry that runs one io and records nothing: the phases share it. */
static void *worker_main(void *argument);

static void run_phase(GridCandidate *candidate, uint32_t partitions, int phase) {
  uint32_t partition;
  for (partition = 0; partition < partitions; ++partition) {
    candidate->io[partition].run_build = phase == 0;
    candidate->io[partition].run_probe = phase == 1;
  }
}

static uint64_t now_ns(void);

static void run_pipeline(GridCandidate *candidate) {
  const uint32_t partitions = candidate->spec.partitions > 0
                                  ? candidate->spec.partitions
                                  : 1;
  uint32_t partition;
  if (partitions == 1 || getenv("JOIN_SERIAL") != NULL) {
    /* Serial mode exists to isolate a partitioning bug from a threading bug:
     * the same slices, run one after another. */
    if (candidate->spec.phases_split) {
      run_phase(candidate, partitions, 0);
      for (partition = 0; partition < partitions; ++partition)
        candidate->kernel(&candidate->io[partition]);
      run_phase(candidate, partitions, 1);
      for (partition = 0; partition < partitions; ++partition)
        candidate->kernel(&candidate->io[partition]);
      return;
    }
    for (partition = 0; partition < partitions; ++partition)
      candidate->kernel(&candidate->io[partition]);
    return;
  }
  if (candidate->spec.phases_split) {
    /* Build and probe each join every worker. Probe writes aggregate arrays;
     * clear must wait for the second barrier as well. */
    run_phase(candidate, partitions, 0);
    for (partition = 0; partition < partitions; ++partition) {
      GridWorker *worker = calloc(1, sizeof *worker);
      worker->kernel = candidate->kernel;
      worker->io = &candidate->io[partition];
      pthread_create(&candidate->threads[partition], NULL, worker_main, worker);
    }
    for (partition = 0; partition < partitions; ++partition)
      pthread_join(candidate->threads[partition], NULL);
    run_phase(candidate, partitions, 1);
    for (partition = 0; partition < partitions; ++partition) {
      GridWorker *worker = calloc(1, sizeof *worker);
      worker->kernel = candidate->kernel;
      worker->io = &candidate->io[partition];
      pthread_create(&candidate->threads[partition], NULL, worker_main, worker);
    }
    for (partition = 0; partition < partitions; ++partition)
      pthread_join(candidate->threads[partition], NULL);
    return;
  }
  for (partition = 0; partition < partitions; ++partition) {
    GridWorker *worker = calloc(1, sizeof *worker);
    worker->kernel = candidate->kernel;
    worker->io = &candidate->io[partition];
    pthread_create(&candidate->threads[partition], NULL, worker_main, worker);
  }
  for (partition = 0; partition < partitions; ++partition)
    pthread_join(candidate->threads[partition], NULL);
}

/* Only used in untimed preflight: compare the actual pipeline result before
 * destroying it. The oracle pass established the expected table contents. */
static uint64_t table_digest(const GridCandidate *candidate) {
  uint64_t hash = UINT64_C(14695981039346656037);
  for (uint32_t slot = 0; slot < candidate->per_table_capacity; ++slot) {
    if (candidate->keys[slot] == 0)
      continue;
    hash = (hash ^ candidate->keys[slot]) * UINT64_C(1099511628211);
    const uint64_t count = candidate->spec.compact_counts
                               ? candidate->counts32[slot] : candidate->counts[slot];
    hash = (hash ^ count) * UINT64_C(1099511628211);
    for (size_t aggregate = 0; aggregate < candidate->aggregate_count; ++aggregate) {
      uint64_t bits;
      memcpy(&bits, &candidate->sums[(size_t)slot * candidate->sums_stride + aggregate],
             sizeof bits);
      hash = (hash ^ bits) * UINT64_C(1099511628211);
    }
    for (size_t carried = 0; carried < AIGEN_JOIN_MAX_CARRIED; ++carried)
      hash = (hash ^ (uint32_t)candidate->carried[
          (size_t)slot * AIGEN_JOIN_MAX_CARRIED + carried]) * UINT64_C(1099511628211);
  }
  return hash;
}

static void run_candidate(GridCandidate *candidate) {
  run_pipeline(candidate);
  if (!candidate->clear_after_run)
    return;
  if (candidate->audit_before_clear && table_digest(candidate) != candidate->digest) {
    candidate->protocol_failed = 1;
    snprintf(candidate->rejection, sizeof candidate->rejection,
             "timed protocol result differs before clear");
  }
  /* One owner clears the whole shared table after all producers have joined.
   * No build/probe worker receives clear_on_count. A local io preserves the
   * next round's phase flags and explicit-clear ABI contract. */
  aigen_join_io clear = candidate->io[0];
  clear.run_build = 0;
  clear.run_probe = 0;
  clear.clear_on_count = 1;
  candidate->kernel(&clear);
  if (candidate->audit_before_clear) {
    int leftover = 0;
    for (uint32_t slot = 0; slot < candidate->per_table_capacity; ++slot) {
      leftover |= candidate->keys[slot] != 0;
      leftover |= candidate->spec.compact_counts ? candidate->counts32[slot] != 0
                                                 : candidate->counts[slot] != 0;
      for (uint32_t aggregate = 0; aggregate < candidate->sums_stride; ++aggregate)
        leftover |= candidate->sums[(size_t)slot * candidate->sums_stride + aggregate] != 0.0;
    }
    if (leftover || clear.groups_seen != candidate->expected_groups) {
      candidate->protocol_failed = 1;
      snprintf(candidate->rejection, sizeof candidate->rejection,
               "timed protocol clear count or empty-table check failed");
    }
  }
}

/* S7: the first probe row whose predicate column can pass `cmp GT threshold`.
 *
 * Only valid when the column is non-decreasing, so the check is part of the
 * function: an unsorted column returns *monotone = 0 and the caller refuses the
 * candidate instead of silently dropping rows that would have matched. */
static int64_t first_row_above(const aigen_dataset *probe,
                               const aigen_column *column, int64_t threshold,
                               int *monotone) {
  const int32_t *values;
  int64_t low;
  int64_t high;
  int64_t index;

  *monotone = 0;
  if (column == NULL || column->element_size != 4 || probe->rows == 0)
    return 0;
  values = aigen_column_bytes(probe, column);
  if (values == NULL)
    return 0;
  for (index = 1; index < (int64_t)probe->rows; ++index)
    if (values[index] < values[index - 1])
      return 0;
  *monotone = 1;
  /* First row with value > threshold. */
  low = 0;
  high = (int64_t)probe->rows;
  while (low < high) {
    const int64_t middle = low + (high - low) / 2;
    if ((int64_t)values[middle] <= threshold)
      low = middle + 1;
    else
      high = middle;
  }
  return low;
}

/* Compile one candidate and verify it against the reference before timing. */
static int prepare(GridCandidate *candidate, const aigen_join_plan *base_plan,
                   const aigen_join_layout *layout, const aigen_dataset *build,
                   const aigen_dataset *probe,
                   const aigen_join_group *reference,
                   const aigen_join_semi *semi, uint32_t capacity,
                   int adaptive_filter, char *err, size_t errlen) {
  aigen_join_plan plan = *base_plan;
  aigen_join_layout active_layout = *layout;
  jitkit_config config;
  LLVMContextRef context;
  LLVMModuleRef module;
  const char *problem = NULL;
  void *entry = NULL;
  jitkit_ledger ledger;
  size_t index;
  candidate->aggregate_count = plan.aggregate_count;

  /* The shared table is only race-free while one worker builds it: two builders
   * insert into the same linear-probing chains, and the grid measured 4 lost
   * groups with two. Serial builds are exact, so this is a design constraint, not
   * a flaky test. The candidate stays in the list so the constraint is visible. */
  if (candidate->spec.serial_only && getenv("JOIN_SERIAL") == NULL) {
    snprintf(candidate->rejection, sizeof candidate->rejection,
             "shared-table build races with %u builders (exact with JOIN_SERIAL=1)",
             candidate->spec.partitions);
    return 0;
  }
  plan.runtime_filter = candidate->spec.runtime_filter < 0
                            ? adaptive_filter
                            : candidate->spec.runtime_filter;
  candidate->runtime_filter_effective = plan.runtime_filter;
  plan.prefetch_distance = candidate->spec.prefetch_distance;
  plan.batch = candidate->spec.batch;
  /* Each partition owns its own table slice, and the generated mask must match
   * that slice, not the sum of all slices: baking the full capacity would let a
   * partition index past its own allocation. */
  {
    const uint32_t partitions = candidate->spec.partitions > 0
                                    ? candidate->spec.partitions
                                    : 1;
    plan.table_capacity = (candidate->spec.private_tables ||
                           candidate->spec.phases_split)
                              ? capacity
                              : capacity / partitions;
    plan.partition_count = partitions;
    plan.no_key_partition = candidate->spec.private_tables;
    plan.no_probe_partition = candidate->spec.phases_split;
    plan.compact_sums = candidate->spec.compact_sums ? plan.aggregate_count : 0;
    plan.probe_depth_one = candidate->spec.depth_one;
    plan.epoch_slots = candidate->spec.epoch_reset;
    plan.build_prefetch_distance = candidate->spec.build_prefetch;
    plan.build_seq_slots = candidate->spec.build_seq;
    plan.low_hash = candidate->spec.low_hash;
    plan.compact_counts = candidate->spec.compact_counts;
    plan.buffered_build = candidate->spec.buffered_build;
    plan.defer_build_count = candidate->spec.defer_build_count;
    plan.blocked_bloom = candidate->spec.blocked_bloom;
    plan.hoist_pointers = candidate->spec.hoist_pointers;
    plan.block_predicate = candidate->spec.block_predicate;
    plan.sorted_merge = candidate->spec.sorted_merge;
    plan.bitmap_filter = candidate->spec.bitmap_filter;
    plan.granule_filter = candidate->spec.granule_filter;
    plan.merge_clean = candidate->spec.merge_clean;
    plan.build_mask = candidate->spec.build_mask;
    plan.build_mask_fast = candidate->spec.build_mask_fast;
    plan.match_mask = candidate->spec.match_mask;
    plan.skip_mask = candidate->spec.skip_mask;
    plan.native_target = candidate->spec.native_target;
    plan.wide_skip = candidate->spec.wide_skip;
    plan.fused_skip_match = candidate->spec.fused_skip_match;
    plan.build_mask_vec = candidate->spec.build_mask_vec;
    plan.block_pass_buffer = candidate->spec.block_pass_buffer;
    plan.probe_skip_block = candidate->spec.probe_skip_block;
    plan.semi_filter_vec = candidate->spec.semi_filter_vec;
    plan.probe_skip_binary = candidate->spec.probe_skip_binary;
    plan.match_prefetch = candidate->spec.match_prefetch;
    plan.defer_group_accum = candidate->spec.defer_group_accum;
    if (plan.semi_filter &&
        (!plan.sorted_merge || semi == NULL || semi->bits == NULL)) {
      snprintf(candidate->rejection, sizeof candidate->rejection,
               "semi filter requires sorted merge and a prepared membership set");
      return 0;
    }
    if (plan.sorted_merge) {
      if (aigen_join_validate(&plan, build, probe, &active_layout, err, errlen) !=
          AIGEN_OK) {
        snprintf(candidate->rejection, sizeof candidate->rejection, "%.*s",
                 (int)(sizeof candidate->rejection - 1), err);
        return 0;
      }
    }

  candidate->range_start = 0;
  if (candidate->spec.predicate_range) {
    const aigen_predicate *predicate =
        layout->probe_predicate_count > 0 ? &plan.probe.predicates[0] : NULL;
    if (predicate == NULL || predicate->op != AIGEN_CMP_GT) {
      snprintf(candidate->rejection, sizeof candidate->rejection,
               "predicate_range needs a > predicate on the probe side");
      return 0;
    }
    candidate->range_start = first_row_above(
        probe, layout->probe_predicates[0], predicate->value_int, &candidate->monotone);
    if (!candidate->monotone) {
      snprintf(candidate->rejection, sizeof candidate->rejection,
               "the probe predicate column is not sorted, so a range would drop "
               "matching rows");
      return 0;
    }
  }
    plan.slot_partition_shift = 0;
    if (candidate->spec.slot_partition) {
      /* The table splits into contiguous slot ranges: `partitions` ranges for
       * the plain slot-range layout, or 256 buckets for the two-level hash
       * (ClickHouse 25.1 style) with the same power-of-two wrap rule. */
      const uint32_t ranges = candidate->spec.two_level ? 256u : partitions;
      uint32_t size = capacity / ranges;
      uint32_t shift = 0;
      if (size == 0 || (size & (size - 1)) != 0) {
        snprintf(candidate->rejection, sizeof candidate->rejection,
                 "capacity %u over %u ranges is not a power-of-two slot range",
                 capacity, ranges);
        return 0;
      }
      while ((1u << shift) < size)
        shift += 1;
      plan.slot_partition_shift = shift;
    }
    if (plan.compact_counts || plan.buffered_build || plan.bitmap_filter ||
        plan.granule_filter) {
      if (aigen_join_validate(&plan, build, probe, &active_layout, err, errlen) != AIGEN_OK) {
        snprintf(candidate->rejection, sizeof candidate->rejection, "%.*s",
                 (int)(sizeof candidate->rejection - 1), err);
        return 0;
      }
    }
    if (getenv("JOIN_DEBUG") != NULL)
      fprintf(stderr, "prepare %s: partitions=%u plan.capacity=%u per=%u\n",
              candidate->spec.name, partitions, plan.table_capacity,
              capacity / partitions);
  }
  memset(&config, 0, sizeof config);
  config.max_object_bytes = 4u << 20;
  config.opt_level = 3;
  if (plan.native_target) {
    jitkit_target_info host;
    if (jitkit_target_host(&host, err, errlen) != JITKIT_OK)
      return 0;
    config.cpu = host.cpu;
    config.features = host.features;
  }
  if (jitkit_create(&config, &candidate->engine, err, errlen) != JITKIT_OK)
    return 0;
  publish_runtime_symbols(candidate->engine, err, errlen);
  context = LLVMContextCreate();
  module = aigen_join_codegen_build(&plan, &active_layout, context, &problem);
  if (module == NULL || jitkit_add_module(candidate->engine, module, err,
                                          errlen) != JITKIT_OK ||
      jitkit_lookup(candidate->engine, "aigen_join_kernel", &entry, err,
                    errlen) != JITKIT_OK) {
    if (module != NULL)
      LLVMDisposeModule(module);
    LLVMContextDispose(context);
    snprintf(candidate->rejection, sizeof candidate->rejection, "%.*s",
             (int)(sizeof candidate->rejection - 1),
             problem != NULL ? problem : err);
    return 0;
  }
  LLVMDisposeModule(module);
  LLVMContextDispose(context);
  candidate->kernel = (void (*)(aigen_join_io *))entry;
  memset(&ledger, 0, sizeof ledger);
  jitkit_ledger_read(candidate->engine, &ledger);
  candidate->object_bytes = ledger.generated_bytes;
  candidate->compile_cpu_ns = ledger.compile_cpu_ns;

  {
    /* A private-table candidate holds one full table per worker, so the total is
     * partitions x capacity; the split-slice candidates share one table. */
    const uint32_t partitions = candidate->spec.partitions > 0
                                    ? candidate->spec.partitions
                                    : 1;
    const size_t tables =
        candidate->spec.private_tables && !candidate->spec.phases_split
            ? partitions
            : 1;
    candidate->tables = tables;
    candidate->per_table_capacity = capacity;
    candidate->keys = calloc((size_t)capacity * tables, sizeof *candidate->keys);
    candidate->sums_stride = aigen_join_sums_stride(&plan);
    candidate->sums = calloc((size_t)capacity * tables * candidate->sums_stride,
                             sizeof *candidate->sums);
    if (candidate->spec.compact_counts)
      candidate->counts32 = calloc((size_t)capacity * tables, sizeof *candidate->counts32);
    else
      candidate->counts = calloc((size_t)capacity * tables, sizeof *candidate->counts);
    if (candidate->spec.epoch_reset) {
      candidate->epochs = calloc((size_t)capacity * tables, sizeof *candidate->epochs);
      candidate->epoch = 1;
    }
    candidate->carried = calloc((size_t)capacity * tables * AIGEN_JOIN_MAX_CARRIED,
                                sizeof *candidate->carried);
  }
  candidate->bloom = calloc((size_t)plan.bloom_bits / 8, 1);
  if (candidate->keys == NULL || candidate->sums == NULL ||
      (candidate->spec.compact_counts ? candidate->counts32 == NULL :
                                       candidate->counts == NULL) || candidate->carried == NULL ||
      candidate->bloom == NULL) {
    snprintf(candidate->rejection, sizeof candidate->rejection,
             "out of memory for capacity %u", capacity);
    return 0;
  }

  /* One io per partition, each owning a disjoint slice of the same table, so the
   * total footprint is unchanged by partitioning. */
  {
    const uint32_t partitions = candidate->spec.partitions > 0
                                    ? candidate->spec.partitions
                                    : 1;
    const uint32_t per_capacity = capacity / partitions;
    uint32_t partition;
    for (partition = 0; partition < partitions; ++partition) {
      aigen_join_io *io = &candidate->io[partition];
      memset(io, 0, sizeof *io);
      io->build_rows = (int64_t)build->rows;
      io->probe_rows = (int64_t)probe->rows;
      io->build_key = aigen_column_bytes(build, layout->build_key);
      io->probe_key = aigen_column_bytes(probe, layout->probe_key);
      io->table_capacity = candidate->per_table_capacity;
      io->run_build = 1;
      io->run_probe = 1;
      io->runtime_filter = candidate->runtime_filter_effective;
      if (candidate->spec.phases_split) {
        /* One shared table: each worker inserts its key subset in phase one, then
         * probes its row range against the finished table in phase two. With S7
         * the range starts where the sorted predicate column stops passing. */
        const int64_t begin = candidate->range_start;
        const int64_t remaining = (int64_t)probe->rows - begin;
        const int64_t per_rows = remaining / partitions;
        io->row_begin = begin + (int64_t)partition * per_rows;
        io->row_end = partition + 1 == partitions ? (int64_t)probe->rows
                                                  : io->row_begin + per_rows;
        io->run_build = 1;
        io->run_probe = 0; /* the runner enables the phase after the barrier */
      }
      if (candidate->spec.private_tables) {
        /* Every worker owns a full table and scans its row range; keys are not
         * partitioned, so the merge at the end adds partial aggregates. */
        const int64_t per_rows = probe->rows / partitions;
        io->row_begin = (int64_t)partition * per_rows;
        io->row_end = partition + 1 == partitions ? (int64_t)probe->rows
                                                  : io->row_begin + per_rows;
      }
      if (candidate->spec.split_scan && partitions > 1) {
        /* Diagnostic only: each worker scans a disjoint row range. The union
         * covers every row once, so the scan is no longer duplicated, and the
         * result is wrong by construction -- this measures the duplication. */
        const int64_t per_rows = probe->rows / partitions;
        io->row_begin = (int64_t)partition * per_rows;
        io->row_end = partition + 1 == partitions ? (int64_t)probe->rows
                                                  : io->row_begin + per_rows;
      }
      io->bloom = candidate->bloom;
      io->bloom_bits = plan.bloom_bits;
      io->partition_index = partition;
      io->partition_count = partitions;
      {
        /* Private tables: one slice per worker. Shared table: every worker uses
         * the same base, which is what makes the phases_split design shared. */
        const uint32_t per = candidate->spec.phases_split
                                 ? capacity
                                 : per_capacity;
        const size_t offset =
            candidate->spec.phases_split ? 0 : (size_t)partition * per;
        io->keys = candidate->keys + offset;
      if (candidate->spec.epoch_reset) {
        io->epochs = candidate->epochs + offset;
        io->epoch = candidate->epoch;
      }
        io->sums = candidate->sums + offset * candidate->sums_stride;
        if (candidate->spec.compact_counts)
          io->counts32 = candidate->counts32 + offset;
        else
          io->counts = candidate->counts + offset;
        io->carried = candidate->carried + offset * AIGEN_JOIN_MAX_CARRIED;
      }
      for (index = 0; index < layout->build_predicate_count; ++index) {
        io->build_predicate_columns[index] =
            aigen_column_bytes(build, layout->build_predicates[index]);
        if (layout->build_predicate_rhs[index] != NULL)
          io->build_predicate_rhs_columns[index] =
              aigen_column_bytes(build, layout->build_predicate_rhs[index]);
      }
      for (index = 0; index < layout->probe_predicate_count; ++index) {
        io->probe_predicate_columns[index] =
            aigen_column_bytes(probe, layout->probe_predicates[index]);
        if (layout->probe_predicate_rhs[index] != NULL)
          io->probe_predicate_rhs_columns[index] =
              aigen_column_bytes(probe, layout->probe_predicate_rhs[index]);
      }
      for (index = 0; index < layout->carried_count; ++index)
        io->carried_columns[index] =
            aigen_column_bytes(build, layout->carried[index]);
      for (index = 0; index < layout->probe_column_count; ++index)
        io->probe_columns[index] =
            aigen_column_bytes(probe, layout->probe_columns[index]);
      if (plan.semi_filter) {
        io->semi_key = aigen_column_bytes(build, active_layout.semi_key);
        io->semi_bits = semi->bits;
        io->semi_key_min = semi->key_min;
        io->semi_key_count = semi->key_count;
      }
    }
  }

  /* Exactness first: run every partition, then merge and compare. Dense sorted
   * merge overwrites its written prefix and does not read prior output, so fill
   * the buffers with garbage first to gate that contract. */
  if (candidate->spec.sorted_merge) {
    memset(candidate->keys, 0x5A,
           (size_t)capacity * candidate->tables * sizeof *candidate->keys);
    if (candidate->spec.compact_counts)
      memset(candidate->counts32, 0x5A,
             (size_t)capacity * candidate->tables * sizeof *candidate->counts32);
    else
      memset(candidate->counts, 0x5A,
             (size_t)capacity * candidate->tables * sizeof *candidate->counts);
    memset(candidate->sums, 0x5A,
           (size_t)capacity * candidate->tables * candidate->sums_stride *
               sizeof *candidate->sums);
    memset(candidate->carried, 0x5A,
           (size_t)capacity * candidate->tables * AIGEN_JOIN_MAX_CARRIED *
               sizeof *candidate->carried);
  }
  run_candidate(candidate);
  {
    aigen_join_group *mine = malloc((size_t)capacity * candidate->tables *
                                     sizeof *mine);
    aigen_join_group *theirs = malloc((size_t)capacity * sizeof *theirs);
    size_t mine_count = 0;
    size_t theirs_count = 0;
    size_t left = 0;
    size_t right = 0;
    int mismatches = 0;
    {
      if (candidate->spec.sorted_merge) {
        const uint32_t partitions = candidate->spec.partitions > 0
                                        ? candidate->spec.partitions
                                        : 1;
        uint32_t partition;
        for (partition = 0; partition < partitions; ++partition) {
          const aigen_join_io *io = &candidate->io[partition];
          const size_t groups = (size_t)io->groups_seen;
          if (groups > (size_t)capacity ||
              mine_count + groups > (size_t)capacity * candidate->tables) {
            mismatches += 1;
            break;
          }
          for (index = 0; index < groups; ++index) {
            mine[mine_count].key = io->keys[index];
            mine[mine_count].count = candidate->spec.compact_counts
                ? io->counts32[index] : io->counts[index];
            memset(mine[mine_count].sums, 0, sizeof mine[mine_count].sums);
            memcpy(mine[mine_count].sums,
                   &io->sums[index * candidate->sums_stride],
                   plan.aggregate_count * sizeof *candidate->sums);
            memcpy(mine[mine_count].carried,
                   &io->carried[index * AIGEN_JOIN_MAX_CARRIED],
                   sizeof mine[mine_count].carried);
            mine_count += 1;
          }
        }
      } else {
        size_t table;
        for (table = 0; table < candidate->tables; ++table) {
          const size_t base = table * (size_t)candidate->per_table_capacity;
          for (index = 0; index < candidate->per_table_capacity; ++index) {
            if (candidate->spec.epoch_reset) {
              if (candidate->epochs[base + index] !=
                  (uint32_t)candidate->epoch)
                continue;
            } else if (candidate->keys[base + index] == 0) {
              continue;
            }
            mine[mine_count].key = (int32_t)candidate->keys[base + index];
            mine[mine_count].count = candidate->spec.compact_counts
                ? candidate->counts32[base + index] : candidate->counts[base + index];
            memset(mine[mine_count].sums, 0, sizeof mine[mine_count].sums);
            memcpy(mine[mine_count].sums,
                   &candidate->sums[(base + index) * candidate->sums_stride],
                   plan.aggregate_count * sizeof *candidate->sums);
            memcpy(mine[mine_count].carried,
                   &candidate->carried[(base + index) * AIGEN_JOIN_MAX_CARRIED],
                   sizeof mine[mine_count].carried);
            mine_count += 1;
          }
        }
      }
      /* Coalesce partial aggregates from private tables: sort by key, then add
       * equal keys. Counts stay exact; sums are added in table order. */
      qsort(mine, mine_count, sizeof *mine, compare_keys);
      if (mine_count > 0) {
        size_t write = 0;
        size_t read;
        for (read = 1; read < mine_count; ++read) {
          if (mine[read].key == mine[write].key) {
            size_t aggregate;
            mine[write].count += mine[read].count;
            for (aggregate = 0; aggregate < AIGEN_JOIN_MAX_AGGS; ++aggregate)
              mine[write].sums[aggregate] += mine[read].sums[aggregate];
          } else {
            write += 1;
            mine[write] = mine[read];
          }
        }
        mine_count = write + 1;
      }
      for (index = 0; index < capacity; ++index)
        if (reference[index].key != 0)
          theirs[theirs_count++] = reference[index];
    }
    qsort(mine, mine_count, sizeof *mine, compare_keys);
    qsort(theirs, theirs_count, sizeof *theirs, compare_keys);
    if (mine_count != theirs_count)
      mismatches += 1;
    while (left < mine_count && right < theirs_count) {
      if (mine[left].key < theirs[right].key) {
        mismatches += 1;
        left += 1;
      } else if (mine[left].key > theirs[right].key) {
        mismatches += 1;
        right += 1;
      } else {
        /* Counts exact; sums with a relative tolerance, because a private-table
         * arm adds per-window partials while the reference adds in row order. */
        {
          const double expected = theirs[right].sums[0];
          const double actual = mine[left].sums[0];
          const double scale =
              fabs(expected) > fabs(actual) ? fabs(expected) : fabs(actual);
          if (mine[left].count != theirs[right].count ||
              fabs(expected - actual) > 1e-9 * (scale > 0.0 ? scale : 1.0))
            mismatches += 1;
        }
        left += 1;
        right += 1;
      }
    }
    candidate->expected_groups = mine_count;
    free(mine);
    free(theirs);
    candidate->exact = mismatches == 0;
    if (!candidate->exact)
      snprintf(candidate->rejection, sizeof candidate->rejection,
               "%d group(s) differ from the reference", mismatches);
  }
  if (candidate->exact && candidate->spec.fused_clear) {
    /* Replay the timed protocol, including reset, before any timer starts. */
    candidate->digest = table_digest(candidate);
    memset(candidate->keys, 0, (size_t)capacity * sizeof *candidate->keys);
    memset(candidate->sums, 0, (size_t)capacity * candidate->sums_stride * sizeof *candidate->sums);
    if (candidate->spec.compact_counts)
      memset(candidate->counts32, 0, (size_t)capacity * sizeof *candidate->counts32);
    else
      memset(candidate->counts, 0, (size_t)capacity * sizeof *candidate->counts);
    candidate->clear_after_run = 1;
    candidate->audit_before_clear = 1;
    run_candidate(candidate);
    candidate->audit_before_clear = 0;
    candidate->exact = !candidate->protocol_failed;
  }
  return candidate->exact;
}

static int fill_semi_phase(const aigen_join_semi_phase *phase, char *err,
                           size_t errlen) {
  if (phase == NULL)
    return AIGEN_OK;
  return aigen_join_semi_fill(phase->inner, phase->key_column,
                              phase->predicates, phase->predicate_count,
                              phase->semi, err, errlen);
}

int aigen_join_grid_semi(const aigen_join_plan *base_plan,
                         const aigen_join_layout *layout,
                         const aigen_dataset *build,
                         const aigen_dataset *probe,
                         const aigen_join_semi_phase *semi_phase,
                         uint32_t capacity, uint32_t rounds,
                         const char *receipt_path) {
  static const GridSpec kSpecs[GRID_CANDIDATES] = {
      {"baseline", 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"parallel2", 0, 0, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared2_slots_fused", 0, 0, 2, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots", 0, 0, 4, 1, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_compact", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_fused", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_lowhash", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_lowhash_c32", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_lowhash_c32_defer", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_lowhash_c32_defer_entry", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared2_slots_lowhash_c32_defer_entry", 0, 0, 2, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_lowhash_c32_b8", 0, 0, 4, 8, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_lowhash_c32_buf8", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_lowhash_b8", 0, 0, 4, 8, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_lowhash_pf4", 0, 4, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_buildseq", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_epoch", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_range", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_d1", 0, 0, 4, 1, 0, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_sums", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_filter", 1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_c32_defer_entry", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_fused", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"parallel2+split_scan", 0, 0, 4, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_block", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_filter_blocked", 1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_filter_hoist", 1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_filter_block", 1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_filter_block_hoist", 1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_filter_blocked_hoist", 1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_c32_defer_entry_hoist", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 2, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_c32_filter_blocked_hoist", 1, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_adaptive_blocked_hoist", -1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_slots_c32_adaptive_hoist", -1, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 2, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_compact_c32", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_compact_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_twolevel256_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"shared4_twolevel256_c32_defer_hoist", 0, 0, 4, 1, 0, 0, 1, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 2, 0, 1, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_bitmap_filter_hoist", 1, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"baseline_compact_c32_granule_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_clean_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_clean_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmask_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmask_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_matchmask_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_matchmask_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_matchmask_skipmask_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_matchmask_skipmask_native_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_matchmask_skipmask_native_wideskip_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_wideskip_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_matchmask_skipmask_native_wideskip_fused_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_wideskip_fused_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_matchmask_skipmask_native_wideskip_fused_vec_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_wideskip_fused_vec_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_matchmask_skipmask_native_wideskip_fused_vec_blockpass_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_matchmask_skipmask_native_wideskip_fused_vec_blockpass_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_matchmask_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_skipmask_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_matchmask_skipmask_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_skipmask_wide_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_matchmask_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_skipmask_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_matchmask_skipmask_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_skipmask_wide_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 1, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_matchmask_blk4_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 4, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_matchmask_blk8_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 8, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_matchmask_blk16_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 16, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_blk8_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 0, 8, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_blk4_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 0, 4, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_blk8_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 0, 8, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_blk16_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 0, 16, 0, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_matchmask_blk8_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 8, 0, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_matchmask_blk8_semivec_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 8, 1, 0, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_matchmask_blk8_semivec_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 8, 1, 0, 0, 0},
      {"sorted_merge_buildmaskfast_vec_matchmask_blk4bin_semivec_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 4, 1, 1, 0, 0},
      {"sorted_merge_buildmaskfast_vec_matchmask_blk8bin_semivec_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 8, 1, 1, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_matchmask_blk4bin_semivec_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 4, 1, 1, 0, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_matchmask_blk8bin_semivec_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 8, 1, 1, 0, 0},
      {"sorted_merge_buildmaskfast_vec_matchmask_blk8bin_semivec_pf_c32_hoist", 0, 0, 1, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 8, 1, 1, 1, 0},
      {"sorted_merge_parallel4_buildmaskfast_vec_matchmask_blk8bin_semivec_pf_c32_hoist", 0, 0, 4, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 0, 8, 1, 1, 1, 0},
      {
          .name = "sorted_merge_dense_c32_hoist",
          .partitions = 1,
          .batch = 1,
          .compact_sums = 1,
          .compact_counts = 1,
          .hoist_pointers = 1,
          .sorted_merge = 1,
          .merge_clean = 1,
          .match_mask = 1,
          .skip_mask = 1,
          .native_target = 1,
          .wide_skip = 1,
          .fused_skip_match = 1,
      },
      {
          .name = "sorted_merge_dense_accum_c32_hoist",
          .partitions = 1,
          .batch = 1,
          .compact_sums = 1,
          .compact_counts = 1,
          .hoist_pointers = 1,
          .sorted_merge = 1,
          .merge_clean = 1,
          .match_mask = 1,
          .skip_mask = 1,
          .native_target = 1,
          .wide_skip = 1,
          .fused_skip_match = 1,
          .defer_group_accum = 1,
      },
      {
          .name = "sorted_merge_buildmask_scalar_blk32bin_pf_c32_hoist",
          .partitions = 1,
          .batch = 1,
          .compact_sums = 1,
          .compact_counts = 1,
          .hoist_pointers = 1,
          .sorted_merge = 1,
          .merge_clean = 1,
          .build_mask = 1,
          .build_mask_fast = 1,
          .build_mask_vec = 1,
          .probe_skip_block = 32,
          .probe_skip_binary = 1,
          .match_prefetch = 1,
      },
      {
          .name = "sorted_merge_buildmask_scalar_blk32bin_pf_accum_c32_hoist",
          .partitions = 1,
          .batch = 1,
          .compact_sums = 1,
          .compact_counts = 1,
          .hoist_pointers = 1,
          .sorted_merge = 1,
          .merge_clean = 1,
          .build_mask = 1,
          .build_mask_fast = 1,
          .build_mask_vec = 1,
          .probe_skip_block = 32,
          .probe_skip_binary = 1,
          .match_prefetch = 1,
          .defer_group_accum = 1,
      },
  };
  GridCandidate candidates[GRID_CANDIDATES];
  aigen_join_group *reference;
  aigen_join_stats stats;
  char err[512] = {0};
  uint32_t round;
  size_t index;
  FILE *receipt;
  double margin = 3.0;
  char reference_answer[512] = {0};
  const long long build_cutoff_days = base_plan->build.predicate_count > 0
                                          ? base_plan->build.predicates[0].value_int
                                          : -1;
  const long long probe_cutoff_days = base_plan->probe.predicate_count > 0
                                          ? base_plan->probe.predicates[0].value_int
                                          : -1;
  const char *margin_text = getenv("JOIN_GRID_MARGIN");
  aigen_join_semi *semi = semi_phase != NULL ? semi_phase->semi : NULL;

  if (base_plan->semi_filter &&
      (semi == NULL || semi->bits == NULL || semi_phase == NULL ||
       semi_phase->inner == NULL || semi_phase->key_column == NULL ||
       (semi_phase->predicate_count > 0 && semi_phase->predicates == NULL))) {
    fprintf(stderr, "semi filter grid requires a prepared semi phase\n");
    return 1;
  }
  if (semi_phase != NULL &&
      (semi == NULL || semi->bits == NULL || semi_phase->inner == NULL ||
       semi_phase->key_column == NULL ||
       (semi_phase->predicate_count > 0 && semi_phase->predicates == NULL))) {
    fprintf(stderr, "semi phase needs inner dataset, key and predicates\n");
    return 1;
  }
  if (margin_text != NULL) {
    char *end = NULL;
    margin = strtod(margin_text, &end);
    if (end == margin_text || *end != '\0' || !isfinite(margin) ||
        margin <= 0.0 || margin > 100.0) {
      fprintf(stderr, "JOIN_GRID_MARGIN must be a finite percentage in (0,100]\n");
      return 1;
    }
  }

  if (getenv("JOIN_GRID_ROUNDS") != NULL)
    rounds = (uint32_t)atoi(getenv("JOIN_GRID_ROUNDS"));
  if (rounds < 3)
    rounds = 3;
  if (rounds > GRID_ROUNDS)
    rounds = GRID_ROUNDS;
  memset(candidates, 0, sizeof candidates);
  reference = calloc(capacity, sizeof *reference);
  if (reference == NULL)
    return 1;
  if (semi_phase != NULL &&
      fill_semi_phase(semi_phase, err, sizeof err) != AIGEN_OK) {
    fprintf(stderr, "semi join: %s\n", err);
    free(reference);
    return 1;
  }
  /* The reference runs with partitioning off and the filter off: it is the
   * oracle, not a candidate. */
  {
    aigen_join_plan oracle_plan = *base_plan;
    oracle_plan.runtime_filter = 0;
    oracle_plan.prefetch_distance = 0;
    oracle_plan.partition_count = 1;
    if (aigen_join_reference_semi(&oracle_plan, build, probe,
                                  base_plan->semi_filter ? semi : NULL,
                                  reference, &stats, err, sizeof err) !=
        AIGEN_OK) {
      fprintf(stderr, "reference: %s\n", err);
      free(reference);
      return 1;
    }
  }
  (void)aigen_join_top_digest(reference, capacity, 10, reference_answer,
                              sizeof reference_answer);
  const double filter_load =
      capacity != 0 ? (double)stats.build_attempts / (double)capacity : 0.0;
  const double filter_reject =
      build->rows != 0
          ? 1.0 - (double)stats.build_attempts / (double)build->rows
          : 0.0;
  const int adaptive_filter =
      filter_load * filter_reject >= AIGEN_RUNTIME_FILTER_MIN_SCORE;

  for (index = 0; index < GRID_CANDIDATES; ++index) {
    /* JOIN_GRID_ONLY=baseline,parallel4 narrows the set: on a memory-tight host,
     * six candidates each holding a table is what pushes the machine into swap,
     * and a swap-bound round cannot decide anything. */
    const char *only = getenv("JOIN_GRID_ONLY");
    candidates[index].spec = kSpecs[index];
    if (only != NULL) {
      char needle[256];
      snprintf(needle, sizeof needle, ",%s,", kSpecs[index].name);
      {
        char haystack[2048];
        snprintf(haystack, sizeof haystack, ",%s,", only);
        if (strstr(haystack, needle) == NULL) {
          candidates[index].spec.partitions = 0; /* skipped below */
        }
      }
    }
    if (candidates[index].spec.partitions == 0)
      continue;
    if (!prepare(&candidates[index], base_plan, layout, build, probe, reference,
                 base_plan->semi_filter ? semi : NULL, capacity, adaptive_filter,
                 err, sizeof err)) {
      /* A candidate that fails is reported, not removed: its rejection is part
       * of the round's evidence. */
      if (candidates[index].rejection[0] == '\0')
        snprintf(candidates[index].rejection,
                 sizeof candidates[index].rejection, "%.*s",
                 (int)(sizeof candidates[index].rejection - 1), err);
    }
    if (candidates[index].exact)
      snprintf(candidates[index].answer, sizeof candidates[index].answer, "%s",
               reference_answer);
  }

  /* Paired rounds: forward on even rounds, reversed on odd. */
  for (round = 0; round < rounds; ++round) {
    const int forward = (round % 2) == 0;
    size_t step;
    for (step = 0; step < GRID_CANDIDATES; ++step) {
      GridCandidate *candidate =
          &candidates[forward ? step : GRID_CANDIDATES - 1 - step];
      uint64_t started = 0;
      /* A diagnostic is timed even though its answer is wrong by construction;
       * it is never ranked (eligible is false above). */
      if (candidate->kernel == NULL)
        continue;
      if (!candidate->exact && !candidate->spec.split_scan &&
          !candidate->spec.depth_one && !candidate->spec.build_seq)
        continue;
      if (semi_phase != NULL) {
        started = now_ns();
        if (fill_semi_phase(semi_phase, err, sizeof err) != AIGEN_OK) {
          fprintf(stderr, "semi join: %s\n", err);
          return 1;
        }
      }
      if (candidate->spec.fused_clear) {
        /* The timed call includes a single count/clear after both barriers.
         * prepare replayed this same protocol with a pre-clear digest audit. */
        if (semi_phase == NULL)
          started = now_ns();
        run_candidate(candidate);
        candidate->samples[candidate->sample_count++] = now_ns() - started;
        continue;
      }
      if (semi_phase == NULL)
        started = now_ns();
      if (candidate->spec.epoch_reset) {
        /* The point of the arm: clearing the table costs one increment instead of
         * capacity*stride bytes inside the timed region. */
        const uint32_t partitions = candidate->spec.partitions > 0
                                        ? candidate->spec.partitions
                                        : 1;
        uint32_t partition;
        candidate->epoch += 1;
        for (partition = 0; partition < partitions; ++partition)
          candidate->io[partition].epoch = candidate->epoch;
      }
      if (!candidate->spec.sorted_merge) {
        memset(candidate->keys, 0, (size_t)capacity * sizeof *candidate->keys);
        if (candidate->spec.compact_counts)
          memset(candidate->counts32, 0, (size_t)capacity * candidate->tables * sizeof *candidate->counts32);
        else
          memset(candidate->counts, 0, (size_t)capacity * candidate->tables * sizeof *candidate->counts);
        /* Reset with the candidate's own stride: the allocation is
         * capacity * tables * sums_stride, so a fixed maximum here overruns it. */
        memset(candidate->sums, 0,
               (size_t)capacity * candidate->tables * candidate->sums_stride *
                   sizeof *candidate->sums);
      }
      run_candidate(candidate);
      candidate->samples[candidate->sample_count++] = now_ns() - started;
    }
  }

  for (index = 0; index < GRID_CANDIDATES; ++index) {
    GridCandidate *candidate = &candidates[index];
    uint64_t deviations[GRID_ROUNDS];
    uint64_t ordered[GRID_ROUNDS];
    double median;
    uint32_t sample;
    if (candidate->sample_count == 0)
      continue;
    memcpy(ordered, candidate->samples, candidate->sample_count * sizeof *ordered);
    qsort(ordered, candidate->sample_count, sizeof *ordered, cmp_u64);
    candidate->best_ns = ordered[0];
    median = median_of(ordered, candidate->sample_count);
    candidate->median_ns = (uint64_t)median;
    for (sample = 0; sample < candidate->sample_count; ++sample)
      deviations[sample] =
          (uint64_t)fabs((double)candidate->samples[sample] - median);
    qsort(deviations, candidate->sample_count, sizeof(uint64_t), cmp_u64);
    candidate->relative_mad =
        median > 0.0 ? median_of(deviations, candidate->sample_count) / median
                     : 1.0;
    candidate->eligible = candidate->exact &&
                          candidate->relative_mad <= 0.10 &&
                          !candidate->spec.split_scan &&
                          !candidate->spec.depth_one &&
                          !candidate->spec.build_seq;
    if (candidate->spec.split_scan && candidate->rejection[0] == '\0')
      snprintf(candidate->rejection, sizeof candidate->rejection,
               "diagnostic: disjoint row range, wrong results by construction");
    if (!candidate->eligible && candidate->rejection[0] == '\0')
      snprintf(candidate->rejection, sizeof candidate->rejection,
               "relMAD %.3f above 0.100", candidate->relative_mad);
  }

  receipt = fopen(receipt_path, "we");
  if (receipt == NULL) {
    fprintf(stderr, "cannot write %s\n", receipt_path);
    return 1;
  }
  fprintf(receipt, "{\"schema\":1,\"tool\":\"aigen_join_grid\",\n");
  /* Basenames only: a receipt is a public artefact, and an absolute operator
   * path is exactly what the privacy gate rejects. */
  fprintf(receipt, " \"dataset\":\"%s + %s\",\"rows\":%llu,\n",
          strrchr(build->path, '/') != NULL ? strrchr(build->path, '/') + 1
                                            : build->path,
          strrchr(probe->path, '/') != NULL ? strrchr(probe->path, '/') + 1
                                            : probe->path,
          (unsigned long long)build->rows);
  fprintf(receipt,
          " \"protocol\":{\"rounds\":%u,\"margin_percent\":%.6g,"
          "\"clear_protocol\":\"hash arms clear once after both barriers; dense sorted merge overwrites groups_seen prefix without capacity clear\","
          "\"max_relative_mad\":0.100,"
          "\"samples_order\":\"chronological\","
          "\"pairing\":\"one visit per candidate per round, forward on even "
          "rounds and reversed on odd rounds\","
          "\"build_cutoff_days\":%lld,\"probe_cutoff_days\":%lld,"
          "\"semi_filter\":%s,\"semi_key_count\":%llu,"
          "\"bloom_bits\":%u},\n",
          rounds, margin, build_cutoff_days, probe_cutoff_days,
          base_plan->semi_filter ? "true" : "false",
          (unsigned long long)(semi != NULL ? semi->key_count : 0),
          base_plan->bloom_bits);
  fprintf(receipt, " \"candidates\":[\n");
  {
    int first = 1;
  for (index = 0; index < GRID_CANDIDATES; ++index) {
    GridCandidate *candidate = &candidates[index];
    uint32_t sample;
    if (candidate->spec.partitions == 0)
      continue;
    if (!first)
      fprintf(receipt, ",\n");
    first = 0;
    fprintf(receipt,
            "  {\"plan\":\"q3\",\"strategy\":\"%s\",\"opt_level\":3,"
            "\"prepared\":%s,\"exact\":%s,\"eligible\":%s,"
            "\"timed_protocol_verified\":%s,"
            "\"runtime_filter\":%s,\"runtime_filter_policy\":\"%s\","
            "\"partitions\":%u,\"groups\":%llu,"
            "\"compact_sums\":%d,\"compact_counts\":%d,"
            "\"blocked_bloom\":%d,\"hoist_pointers\":%d,\"block_predicate\":%d,"
            "\"sorted_merge\":%d,\"defer_group_accum\":%d,"
            "\"semi_filter\":%d,\"two_level\":%d,"
            "\"bitmap_filter\":%d,\"granule_filter\":%d,"
            "\"probe_skip_block\":%d,\"semi_filter_vec\":%d,"
            "\"probe_skip_binary\":%d,\"match_prefetch\":%d,"
            "\"median_ns\":%llu,\"best_ns\":%llu,\"relative_mad\":%.4f,"
            "\"digest\":\"%016llx\",\"object_bytes\":%llu,"
            "\"compile_cpu_ns\":%llu,\"rejection\":\"%s\","
            "\"answer\":\"%s\",\"samples_ns\":[",
            candidate->spec.name, candidate->kernel != NULL ? "true" : "false",
            candidate->exact ? "true" : "false",
            candidate->eligible ? "true" : "false",
            candidate->exact && !candidate->protocol_failed ? "true" : "false",
            candidate->runtime_filter_effective ? "true" : "false",
            candidate->spec.runtime_filter < 0 ? "adaptive-grid" : "grid-candidate",
            candidate->spec.partitions > 0 ? candidate->spec.partitions : 1u,
            (unsigned long long)candidate->expected_groups,
            candidate->spec.compact_sums ? 1 : 0,
            candidate->spec.compact_counts ? 1 : 0,
            candidate->spec.blocked_bloom ? 1 : 0,
            candidate->spec.hoist_pointers ? 1 : 0,
            candidate->spec.block_predicate ? 1 : 0,
            candidate->spec.sorted_merge ? 1 : 0,
            candidate->spec.defer_group_accum ? 1 : 0,
            base_plan->semi_filter ? 1 : 0,
            candidate->spec.two_level ? 1 : 0,
            candidate->spec.bitmap_filter ? 1 : 0,
            candidate->spec.granule_filter ? 1 : 0,
            candidate->spec.probe_skip_block,
            candidate->spec.semi_filter_vec,
            candidate->spec.probe_skip_binary,
            candidate->spec.match_prefetch,
            (unsigned long long)candidate->median_ns,
            (unsigned long long)candidate->best_ns, candidate->relative_mad,
            (unsigned long long)candidate->digest,
            (unsigned long long)candidate->object_bytes,
            (unsigned long long)candidate->compile_cpu_ns,
            candidate->rejection, candidate->answer);
    for (sample = 0; sample < candidate->sample_count; ++sample)
      fprintf(receipt, "%s%llu", sample == 0 ? "" : ",",
              (unsigned long long)candidate->samples[sample]);
    fprintf(receipt, "]}");
  }
  fprintf(receipt, "\n ],\n \"winner\":null,\n \"decision\":\"measured\"}\n");
  }
  fclose(receipt);

  fprintf(stderr, "join grid: %u candidates, %u rounds\n", GRID_CANDIDATES,
          rounds);
  for (index = 0; index < GRID_CANDIDATES; ++index) {
    GridCandidate *candidate = &candidates[index];
    fprintf(stderr,
            "  %-18s median=%8.3f ms relMAD=%.3f %s%s%s\n",
            candidate->spec.name, (double)candidate->median_ns / 1e6,
            candidate->relative_mad,
            candidate->eligible ? "eligible" : "ineligible",
            candidate->rejection[0] != '\0' ? " (" : "",
            candidate->rejection[0] != '\0' ? candidate->rejection : "");
  }

  int protocol_failed = 0;
  for (index = 0; index < GRID_CANDIDATES; ++index) {
    GridCandidate *candidate = &candidates[index];
    if (candidate->engine != NULL)
      jitkit_destroy(candidate->engine, NULL, err, sizeof err);
    free(candidate->keys);
    free(candidate->sums);
    free(candidate->counts);
    free(candidate->counts32);
    free(candidate->carried);
    free(candidate->bloom);
    protocol_failed |= candidate->protocol_failed;
  }
  free(reference);
  return protocol_failed ? 1 : 0;
}

int aigen_join_grid(const aigen_join_plan *base_plan,
                    const aigen_join_layout *layout,
                    const aigen_dataset *build, const aigen_dataset *probe,
                    uint32_t capacity, uint32_t rounds,
                    const char *receipt_path) {
  return aigen_join_grid_semi(base_plan, layout, build, probe, NULL, capacity,
                              rounds, receipt_path);
}
