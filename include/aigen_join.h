/* ai-gen joins: the two-input kernel, which is the first shape a single scan
 * cannot test.
 *
 * Build a hash table from the smaller side, probe it with the larger side, and
 * aggregate per joined key -- TPC-H Q3's shape. The table lives in caller-owned
 * memory because a real group domain has hundreds of thousands of entries, not
 * the 64 a fixed ABI array can hold.
 */
#ifndef AIGEN_JOIN_H
#define AIGEN_JOIN_H

#include <stddef.h>
#include <stdint.h>

#include "aigen.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AIGEN_JOIN_MAX_AGGS 4u
#define AIGEN_JOIN_MAX_CARRIED 4u
/* Dense-domain admission bound for the semi-join membership set: 128 Mi bits. */
#define AIGEN_JOIN_SEMI_MAX_KEYS ((uint64_t)1 << 27)

/* The slot hash, in one place: the generated kernel bakes it and a harness that
 * pre-orders the build side by slot must use the same multiplier, or the order it
 * produces has nothing to do with the order the kernel inserts in. */
#define AIGEN_JOIN_HASH_MULT 2654435761u
#define AIGEN_RUNTIME_FILTER_MIN_SCORE 0.23

/* One side of the join: its join-key column, its own predicate list, and (build
 * side only) the columns carried into the result. */
typedef struct {
  const char *key_column;
  aigen_predicate predicates[AIGEN_MAX_PREDICATES];
  size_t predicate_count;
} aigen_join_side;

typedef struct {
  aigen_join_side build;
  aigen_join_side probe;
  /* Aggregates over probe-side expressions, keyed by the joined build key. */
  aigen_aggregate aggregates[AIGEN_JOIN_MAX_AGGS];
  size_t aggregate_count;
  /* Carried from the build row into the result: TPC-H Q3 prints the order date
   * and shipping priority next to the revenue. */
  const char *carried_columns[AIGEN_JOIN_MAX_CARRIED];
  size_t carried_count;
  /* Power-of-two table size, allocated by the caller. */
  uint32_t table_capacity;
  /* Build a bloom filter over the build keys and consult it before probing.
   * `bloom_bits` is caller-chosen (power of two); 0 disables it. */
  int runtime_filter;
  uint32_t bloom_bits;
  /* Shared-nothing partitioning: partition p owns the keys where
   * `key & (partition_count-1) == p`. Each partition gets its own table, so a
   * thread per partition can build and probe independently. */
  uint32_t partition_count;
  /* Which partition this instance owns. */
  uint32_t partition_index;
  /* When set, the kernel ignores the key-partition guard: a worker owns a whole
   * table and a disjoint row range, so it must see every key in its rows. */
  int no_key_partition;
  /* Probe side only: the probe scans every row of its window and looks keys up in
   * the one shared table, so it must not drop keys it did not build. */
  int no_probe_partition;
  /* S6: split the table into `partition_count` contiguous slot ranges, each owned
   * by one worker, and confine probing to the key's own range. Non-zero is
   * log2(bucket size). A smaller shift than log2(capacity/partition_count) makes
   * 256 two-level buckets; builders own buckets where
   * `(bucket & (partition_count-1)) == partition_index`. */
  uint32_t slot_partition_shift;
  /* Layout: the aggregate slots per group. 0 keeps the fixed AIGEN_JOIN_MAX_AGGS
   * stride; setting it packs the aggregates the plan actually uses, which is the
   * probe's hot stride (a Q3 group needs 1 sum, not 8). */
  uint32_t compact_sums;
  /* Counts are uint32_t when set. Validation requires probe.rows <= UINT32_MAX.
   * Caller starts counts at zero for each whole run; split phases/windows share
   * that run. The default retains uint64_t storage. */
  int compact_counts;
  /* Experimental single-pass build: 16 local buckets of 8 keys and original
   * rows, drained on full and at EOF. Requires slot-range ownership. */
  int buffered_build;
  /* Opt-in split-phase contract: build-only calls with no clear request skip
   * the table count and report groups_seen = 0. Probe, count-only, full and
   * explicit-clear calls retain the count. 1 gates each count iteration; 2 gates
   * once at the count entry. Default preserves legacy behavior. */
  int defer_build_count;
  /* Diagnostic only: stop after the first slot instead of walking the chain. It
   * measures how much of the probe is the chain walk (and therefore how much a
   * wider probe vector could win); results are wrong by construction. */
  int probe_depth_one;
  /* Epoch reset: a slot is empty when its epoch is stale, so the harness clears
   * the table by incrementing a counter instead of writing capacity*stride bytes
   * inside the timed region. Requires io->epochs. */
  int epoch_slots;
  /* Probe rows per iteration: 1 is the scalar loop, 8 computes eight slots and
   * issues their prefetches before resolving any chain (S3 in
   * scripts/formal_join.py: every row exactly once, tails included). */
  int batch;
  /* Prefetch distance in probe rows: 0 disables it, N prefetches the slots for
   * rows i+1..i+N on every iteration, so a chain at row i finds its table line
   * already requested by an earlier iteration. */
  int prefetch_distance;
  /* Build-side prefetch depth: each build iteration requests the table line for a
   * row it will insert a few rows later. Inserts miss by construction (random
   * slots), so unlike the probe this does not depend on the working set. */
  int build_prefetch_distance;
  /* Diagnostic only: insert at slot = row & mask instead of the hash slot, so the
   * build walks the table sequentially. It is the ceiling for any build-layout
   * change (radix partitioning, sorting); results are wrong by construction. */
  int build_seq_slots;
  /* Radix-ordered build: the kernel reads build_order[i] as the row to insert, and
   * the caller must supply a permutation (identity is allowed). This is a plan flag
   * rather than a runtime NULL check because a load through a null base cannot be
   * made safe by a select. */
  int radix_build;
  /* Hash choice. 0: multiply-shift (spreads keys over the table). 1: low bits of the
   * key (slot = key & mask). The second is not a hash at all: it is sequential when
   * the build side is sorted by key, which is how a sorted input makes the build
   * walk the table in order instead of jumping. The cost is the probe's
   * distribution, so both phases have to be measured. */
  int low_hash;
  /* Blocked runtime filter: one aligned 64-bit word holds both bloom bits for a
   * key, so the probe pays one word load instead of two random byte loads. */
  int blocked_bloom;
  /* Dense-domain static bitmap filter: one bit per key in [min,max], exact
   * membership with no false positives when the key range fits bloom_bits.
   * Requires runtime_filter and bloom_bits, and rejects blocked_bloom. */
  int bitmap_filter;
  /* Granule pruning: skip probe row blocks whose ordered key range lies
   * outside the passing build key min/max. Requires non-decreasing probe key,
   * scalar probe and no block predicate/sorted merge; 256 rows per granule. */
  int granule_filter;
  /* Redundant-work cleanup for sorted merge: omit the build-key zero sentinel
   * branch (validation guarantees nonzero keys) and skip zeroing carried slots
   * that the carried copy overwrites. */
  int merge_clean;
  /* Sorted merge only: keep per-group sums and counts in local accumulators
   * and write them once at group end, replacing a read-modify-write for every
   * matched probe row. The output values and row accumulation order are
   * unchanged. */
  int defer_group_accum;
  /* Build-side predicate compaction: build a 32-row passing mask per block and
   * iterate set bits, avoiding a hard-to-predict branch per build row. Requires
   * sorted_merge and merge_clean. */
  int build_mask;
  /* Bounds-free lowering for build_mask: full 32-row blocks skip per-lane
   * in-range checks and only the final partial block uses a bounded tail loop.
   * Requires build_mask. */
  int build_mask_fast;
  /* Match-run mask compaction for sorted merge: evaluate 8 probe rows at a
   * time branchlessly for key equality and probe predicates, iterate only
   * passing bits, and advance by the trailing equal-key count. Requires
   * sorted_merge. */
  int match_mask;
  /* Skip-run mask compaction for sorted merge: compare 8 probe keys at a time
   * against the build key and advance by the trailing less-than count, avoiding
   * the per-group scalar skip loop exit. Requires sorted_merge. */
  int skip_mask;
  /* Sorted-merge scalar skip block: on sorted probe keys, test the last key of
   * a block of N rows against the build key and advance N rows when it is
   * smaller, then finish with the scalar skip. 0 disables the block loop; N
   * must be at least 2. Requires sorted_merge and excludes skip_mask. */
  int probe_skip_block;
  /* Branchless binary tail inside the stopped probe skip block: when the block
   * is full but its last key reached the build key, binary-search the block
   * with selects instead of scanning rows. Requires probe_skip_block to be a
   * power of two in 2..64. */
  int probe_skip_binary;
  /* Prefetch probe predicate columns for the stopped skip block before the
   * binary tail search, hiding their load latency before the match stage.
   * Requires probe_skip_binary. */
  int match_prefetch;
  /* Native target codegen: compile the generated join kernel for the host CPU
   * and feature set instead of the generic target. Requires sorted_merge. */
  int native_target;
  /* Wide skip-run mask: compare 16 probe keys per full skip block instead of
   * 8. Requires skip_mask. */
  int wide_skip;
  /* Reuse the 16-lane skip block's loaded probe keys to derive the equality
   * mask for the common case where the match run ends inside that block.
   * Requires skip_mask, wide_skip and match_mask. */
  int fused_skip_match;
  /* Build the 32-row build mask with two 16-lane i32 compares instead of the
   * scalar builder's auto-vectorized reduction. Requires sorted merge and
   * build_mask_fast. */
  int build_mask_vec;
  /* Use the runtime-dispatched SIMD semi membership helper for full 32-row
   * build mask blocks instead of straight-line per-lane bitset tests. Requires
   * semi_filter, sorted merge, build_mask, build_mask_fast and build_mask_vec. */
  int semi_filter_vec;
  /* Buffer fused fast-path pass groups per 32-row build block, prefetch their
   * aggregate columns, and aggregate at block end. Requires fused_skip_match,
   * build_mask and build_mask_fast. */
  int block_pass_buffer;
  /* Hoist immutable io pointer fields once at kernel entry instead of reloading
   * them from the io struct in every row or chain iteration. */
  int hoist_pointers;
  /* Branchless probe predicate: build a 64-bit passing mask for a fixed row
   * block, then walk set bits in ascending row order. */
  int block_predicate;
  /* Emit a prefetch of the next probe row's slot before the current row's chain:
   * the cost split says probe latency dominates, and the next slot is known one
   * iteration early. */
  int prefetch;
  /* Sorted merge join: admitted only when the build key is strictly increasing,
   * the probe key is non-decreasing, and the passing build row count fits the
   * table capacity. Writes dense groups 0..out-1 in key order; validation
   * rejects the combination with partitioning, bloom, batching and prefetch. */
  int sorted_merge;
  /* Exact build-side semi-join filter: when set, a build row also passes only if
   * its `semi_key_column` value is present in the dense membership set supplied
   * through io->semi_bits. Requires sorted_merge; the two-table path leaves this
   * zero and never touches the extra io fields. */
  int semi_filter;
  const char *semi_key_column;
  /* Which phases the kernel and the reference run. Splitting them is how the
   * cost of a two-input pipeline is attributed: build, probe, or both. */
  int phases; /* AIGEN_JOIN_PHASE_* */
} aigen_join_plan;

enum {
  AIGEN_JOIN_PHASE_BOTH = 0,
  AIGEN_JOIN_PHASE_BUILD = 1,
  AIGEN_JOIN_PHASE_PROBE = 2
};

/* What the generated kernel reads and writes. Arrays are `table_capacity` long;
 * `keys[i] == 0` means empty, and a real key is remapped so it is never 0. */
typedef struct {
  int64_t build_rows;
  int64_t probe_rows;
  const int32_t *build_key;
  const int32_t *probe_key;
  const void *build_predicate_columns[AIGEN_MAX_PREDICATES];
  const void *build_predicate_rhs_columns[AIGEN_MAX_PREDICATES];
  const void *probe_predicate_columns[AIGEN_MAX_PREDICATES];
  const void *probe_predicate_rhs_columns[AIGEN_MAX_PREDICATES];
  /* Semi-join filter inputs, read only when plan.semi_filter is set. */
  const int32_t *semi_key;
  const uint64_t *semi_bits;
  int64_t semi_key_min;
  uint64_t semi_key_count;
  const void *carried_columns[AIGEN_JOIN_MAX_CARRIED];
  const void *probe_columns[AIGEN_MAX_COLUMNS];

  /* Phase flags: the generated module always contains both phases, and these
   * decide which ones run. Timing a phase is then a matter of setting one flag,
   * with no second module and no separate symbol. */
  int64_t run_build;
  int64_t run_probe;
  /* Diagnostic only: when row_end is non-zero, this instance scans the row range
   * [row_begin, row_end) instead of all probe rows. It measures how much of the
   * probe time is the duplicated scan that key partitioning causes; the result is
   * wrong by construction, so it is never ranked. */
  int64_t row_begin;
  int64_t row_end;
  /* Runtime filter: a bloom filter over the build keys, built by the build
   * phase and consulted before the table is touched. A probe row that cannot be
   * in the build side stops after two bit tests instead of walking a chain to
   * prove absence. Caller-allocated, `bloom_bits` a power of two. */
  uint8_t *bloom;
  uint32_t bloom_bits;
  int64_t runtime_filter;
  uint32_t table_capacity;
  /* Which partition this instance owns, and how many exist. The kernel skips
   * rows belonging to other partitions. */
  int64_t partition_index;
  int64_t partition_count;
  uint32_t *keys;
  double *sums;     /* capacity * aigen_join_sums_stride(plan) */
  uint64_t *counts; /* capacity */
  uint32_t *counts32; /* capacity, used only with plan.compact_counts */
  /* Epoch reset: when `epochs` is non-NULL a slot is occupied iff
   * epochs[slot] == epoch, so a round clears the table by incrementing `epoch`
   * instead of writing capacity*stride bytes. keys[] then carries no empty
   * sentinel meaning and must be read through the epoch test. */
  uint32_t *epochs;
  int64_t epoch;
  /* Clear-on-count contract: when set, the kernel zeroes each slot while the count
   * phase walks it, so the caller does not clear the table between runs. The
   * caller must then NOT read the table after the run -- the result is gone. Set
   * it only for timed rounds; exactness and digest passes need clear = 0. */
  int64_t clear_on_count;
  /* Optional build-row order: when non-NULL, build_row = build_order[i] instead of
   * i. A harness that buckets the build rows by slot (radix) passes the permutation
   * here, so the inserts walk the table in bucket order without the kernel holding
   * the buckets itself. NULL keeps the plain order. */
  const int32_t *build_order;
  int32_t *carried; /* capacity * AIGEN_JOIN_MAX_CARRIED */
  uint64_t groups_seen; /* out */
} aigen_join_io;

/* Resolved columns, in the order the plan lists them. */
typedef struct {
  const aigen_column *build_key;
  const aigen_column *probe_key;
  const aigen_column *semi_key;
  const aigen_column *build_predicates[AIGEN_MAX_PREDICATES];
  const aigen_column *build_predicate_rhs[AIGEN_MAX_PREDICATES];
  size_t build_predicate_count;
  const aigen_column *probe_predicates[AIGEN_MAX_PREDICATES];
  const aigen_column *probe_predicate_rhs[AIGEN_MAX_PREDICATES];
  size_t probe_predicate_count;
  const aigen_column *carried[AIGEN_JOIN_MAX_CARRIED];
  size_t carried_count;
  /* Index into carried[] for each aggregate gate, or -1 when ungated. */
  int aggregate_gate_carried[AIGEN_JOIN_MAX_AGGS];
  int aggregate_gate_count;
  const aigen_column *probe_columns[AIGEN_MAX_COLUMNS];
  size_t probe_column_count;
  int64_t build_key_min;
  int64_t build_key_max;
  int bitmap_filter_admissible;
  int64_t granule_key_min;
  int64_t granule_key_max;
  int granule_has_keys;
} aigen_join_layout;

/* The aggregate slots per group the generated kernel writes: the plan's compact
 * stride when set, otherwise the fixed AIGEN_JOIN_MAX_AGGS. The harness allocates
 * with this, so a layout change cannot silently disagree with the kernel. */
uint32_t aigen_join_sums_stride(const aigen_join_plan *plan);

aigen_status aigen_join_count_build_passing(const aigen_join_plan *plan,
                                            const aigen_dataset *build,
                                            const aigen_join_layout *layout,
                                            uint64_t *passing);

aigen_status aigen_join_validate(const aigen_join_plan *plan,
                                 const aigen_dataset *build,
                                 const aigen_dataset *probe,
                                 aigen_join_layout *layout, char *err,
                                 size_t errlen);

typedef struct {
  int32_t key;
  int32_t carried[AIGEN_JOIN_MAX_CARRIED];
  uint64_t count;
  double sums[AIGEN_JOIN_MAX_AGGS];
} aigen_join_group;

typedef struct {
  uint64_t groups;
  uint64_t joined_rows;
  /* Probe-chain instrumentation from the reference: attempts and total steps.
   * avg chain = probe_steps / probe_attempts, which is what a hash change has
   * to move. */
  uint64_t probe_attempts;
  uint64_t probe_steps;
  uint64_t build_attempts;
  uint64_t build_steps;
  /* Probe rows the runtime filter stopped before the table was touched. */
  uint64_t runtime_filtered;
} aigen_join_stats;

/* Exact dense membership set for a build-side semi-join filter. `bits` is owned
 * by the set and over [key_min, key_min+key_count); prepare allocates it by
 * scanning the filtered inner side once, fill rebuilds the membership bits and
 * is the timed phase. Both require an i32 inner key column. */
typedef struct {
  uint64_t *bits;
  uint8_t *scratch; /* packed-rounding byte staging buffer owned by the set */
  int64_t key_min;
  uint64_t key_count;
  int sequential_keys; /* inner key column is key_min + row for every row */
} aigen_join_semi;

aigen_status aigen_join_semi_prepare(const aigen_dataset *inner,
                                     const char *key_column,
                                     const aigen_predicate *predicates,
                                     size_t predicate_count,
                                     aigen_join_semi *semi, char *err,
                                     size_t errlen);
aigen_status aigen_join_semi_fill(const aigen_dataset *inner,
                                  const char *key_column,
                                  const aigen_predicate *predicates,
                                  size_t predicate_count,
                                  aigen_join_semi *semi, char *err,
                                  size_t errlen);
void aigen_join_semi_release(aigen_join_semi *semi);

/* Plain C reference: the same build/probe hash join. */
aigen_status aigen_join_reference(const aigen_join_plan *plan,
                                  const aigen_dataset *build,
                                  const aigen_dataset *probe,
                                  aigen_join_group *groups,
                                  aigen_join_stats *stats, char *err,
                                  size_t errlen);

/* Reference with the optional semi-join membership set the plan refers to. */
aigen_status aigen_join_reference_semi(const aigen_join_plan *plan,
                                       const aigen_dataset *build,
                                       const aigen_dataset *probe,
                                       const aigen_join_semi *semi,
                                       aigen_join_group *groups,
                                       aigen_join_stats *stats, char *err,
                                       size_t errlen);

/* Timed semi-join phase inputs for the grid: each timed candidate visit
 * rebuilds the membership bits from `inner` before running its kernel, so a
 * full-Q3 grid candidate total includes the customer semi-join phase. */
typedef struct {
  const aigen_dataset *inner;
  const char *key_column;
  const aigen_predicate *predicates;
  size_t predicate_count;
  aigen_join_semi *semi;
} aigen_join_semi_phase;

/* Top-N by sums[0] descending (ties by key ascending): the form a TPC-H Q3
 * answer is compared in. Returns an FNV-1a digest of the selected rows and fills
 * `out` with "<key>:<sum0> " entries when it is large enough. */
uint64_t aigen_join_top_digest(aigen_join_group *groups, size_t capacity,
                               size_t top, char *out, size_t outlen);

/* Candidate grid over the join plan: paired rounds, relMAD eligibility, and a
 * receipt in the same schema `aigen_autobench` uses, so `auto_plan.py` decides.
 * Returns 0 when the receipt was written. */
int aigen_join_grid(const aigen_join_plan *base_plan,
                    const aigen_join_layout *layout,
                    const aigen_dataset *build, const aigen_dataset *probe,
                    uint32_t capacity, uint32_t rounds,
                    const char *receipt_path);

/* Same grid with an optional timed semi-join membership phase and membership
 * set; requires a prepared `semi_phase->semi` when `base_plan->semi_filter` is
 * set and rejects hash-path candidates that cannot carry the filter. */
int aigen_join_grid_semi(const aigen_join_plan *base_plan,
                         const aigen_join_layout *layout,
                         const aigen_dataset *build,
                         const aigen_dataset *probe,
                         const aigen_join_semi_phase *semi_phase,
                         uint32_t capacity, uint32_t rounds,
                         const char *receipt_path);

#ifdef __cplusplus
}
#endif

#endif /* AIGEN_JOIN_H */
