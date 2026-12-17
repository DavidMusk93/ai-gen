/* Adaptive join policy: pick the execution shape from measured data properties.
 *
 * Optimization is dynamic. The same kernel wins or loses depending on
 * cardinality (how many groups the probe will create) and on how much memory the
 * host has to spare at that moment, so the decision is a function of those two
 * numbers rather than a constant baked into a harness:
 *
 *   groups      -> table capacity, and whether the table fits at all
 *   footprint   -> how many slots owners are worth it, if any
 *   mem_available -> whether the chosen shape still fits *now*
 *
 * Every threshold below cites the receipt that set it. Where a case is not
 * covered by a measurement the policy answers "measure" (0) instead of guessing.
 */
#ifndef AIGEN_JOIN_POLICY_H
#define AIGEN_JOIN_POLICY_H

#include <stdint.h>

typedef struct {
  uint64_t build_rows;
  uint64_t probe_rows;
  /* Groups the probe will create. Callers estimate it (sample or metadata); it is
   * the number that decides the capacity. */
  uint64_t groups_estimate;
  /* Bytes the host can spare right now (MemAvailable). */
  uint64_t mem_available_bytes;
  /* Aggregates the plan declares; the table's per-group stride. */
  uint32_t aggregate_count;
  uint32_t carried_count;
  uint32_t cores;
  /* Bytes a harness needs per group beyond the table: row buffers, passenger
   * columns, the harness's own dense copy for exactness checks. */
  uint64_t harness_bytes_per_group;
  /* Set when the build (and probe) inputs are clustered by the join key: then the
   * order-preserving slot makes both phases walk the table in order. */
  int keys_sorted;
} aigen_join_inputs;

typedef struct {
  const char *shape;       /* "shared_slots_compact", "shared_slots", "key_partition", "reject" */
  uint32_t partitions;     /* slot-range owners (1 = no partitioning) */
  uint32_t table_capacity; /* slots, a power of two */
  uint32_t compact_sums;   /* stride = aggregate_count when set */
  uint32_t slot_partition_shift;
  /* 1 when the decision uses slot = key & mask (keys_sorted and room to spare). */
  uint32_t low_hash;
  uint64_t table_bytes;
  /* Why this shape: short, stable strings so a receipt can be compared. */
  const char *reason;
  /* The grid candidate name this decision corresponds to, so a receipt and the
   * policy can be compared by name instead of by translation. */
  char candidate[48];
} aigen_join_decision;

/* 1 when a decision was produced, 0 when the inputs are outside what has been
 * measured (the caller must then measure instead of trusting a rule). */
int aigen_join_choose(const aigen_join_inputs *inputs,
                      aigen_join_decision *decision);

#endif
