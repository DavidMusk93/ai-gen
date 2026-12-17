#include "aigen_join_policy.h"

#include <stdio.h>
#include <string.h>

/* Sizing constants, each from a measurement rather than from taste:
 *  - capacity = next power of two >= 1.3x the estimated groups: S2 in
 *    scripts/formal_join.py (a table that cannot hold the groups returns a wrong
 *    answer, so the margin must exceed the estimate's error);
 *  - partitioning needs the table to be big enough that a worker's slice is
 *    worth its barrier: measured at SF1 (1M slots) and SF2 (2M slots), where
 *    three and four owners won; below that the harness's own start-up dominates. */
#define AIGEN_POLICY_CAPACITY_MARGIN_NUM 13u
#define AIGEN_POLICY_CAPACITY_MARGIN_DEN 10u
#define AIGEN_POLICY_MIN_PARTITION_SLOTS 131072u
#define AIGEN_POLICY_MIN_GROUPS_TO_PARTITION 65536u
/* Compacting the aggregate stride measured 13.4% faster at SF2 (table 56 MB) and
 * nothing at SF1 (28 MB, inside noise) -- feedback/0033. Below this table size the
 * measured answer is "do not bother", so the policy does not. */
#define AIGEN_POLICY_COMPACT_MIN_TABLE_BYTES (48ull * 1024ull * 1024ull)
/* An order-preserving slot (slot = key & mask) made the build 4-6x faster at SF1
 * because the build input is sorted by key and the table is then walked in order
 * (feedback/0045). It needs the table to hold every key without wrapping, so it is
 * only chosen when the capacity has room for the groups with the usual margin. */
#define AIGEN_POLICY_LOW_HASH_MIN_SLACK_NUM 14u
#define AIGEN_POLICY_LOW_HASH_MIN_SLACK_DEN 10u
/* Leave room for the OS: the harness may use at most half of what is free. */
#define AIGEN_POLICY_MEMORY_SHARE 2u

static uint32_t next_power_of_two(uint64_t value) {
  uint32_t result = 1;
  while ((uint64_t)result < value && result < (1u << 31))
    result <<= 1;
  return result;
}

static uint32_t clamp(uint32_t value, uint32_t low, uint32_t high) {
  if (value < low)
    return low;
  if (value > high)
    return high;
  return value;
}

int aigen_join_choose(const aigen_join_inputs *inputs,
                      aigen_join_decision *decision) {
  uint64_t wanted;
  uint32_t capacity;
  uint32_t stride;
  uint64_t per_group;
  uint64_t table_bytes;
  uint32_t owners;
  uint64_t budget;

  if (inputs == NULL || decision == NULL || inputs->groups_estimate == 0 ||
      inputs->cores == 0)
    return 0;
  memset(decision, 0, sizeof *decision);

  wanted = inputs->groups_estimate * AIGEN_POLICY_CAPACITY_MARGIN_NUM /
           AIGEN_POLICY_CAPACITY_MARGIN_DEN;
  capacity = next_power_of_two(wanted);
  if (capacity == 0)
    return 0;
  stride = inputs->aggregate_count > 0 ? inputs->aggregate_count : 1;
  /* keys (4) + aggregate slots + counts (8) + carried (4 each) */
  per_group = 4u + (uint64_t)stride * sizeof(double) + sizeof(uint64_t) +
              (uint64_t)inputs->carried_count * sizeof(int32_t);
  table_bytes = (uint64_t)capacity * per_group;

  budget = inputs->mem_available_bytes / AIGEN_POLICY_MEMORY_SHARE;
  if (budget == 0 || table_bytes > budget) {
    decision->shape = "reject";
    decision->partitions = 0;
    decision->table_capacity = capacity;
    decision->table_bytes = table_bytes;
    decision->reason =
        "table does not fit in half the free memory: shrink the capacity, spill, "
        "or free memory before running";
    snprintf(decision->candidate, sizeof decision->candidate, "reject");
    return 1;
  }

  decision->table_capacity = capacity;
  decision->table_bytes = table_bytes;
  decision->compact_sums = table_bytes >= AIGEN_POLICY_COMPACT_MIN_TABLE_BYTES;

  owners = inputs->cores > 4 ? 4 : inputs->cores;
  if (inputs->groups_estimate < AIGEN_POLICY_MIN_GROUPS_TO_PARTITION ||
      capacity < AIGEN_POLICY_MIN_PARTITION_SLOTS)
    owners = 1;
  /* Never give a worker a slot range smaller than the smallest measured win. */
  while (owners > 1 && capacity / owners < AIGEN_POLICY_MIN_PARTITION_SLOTS)
    owners >>= 1;
  decision->partitions = clamp(owners, 1, 4);
  decision->shape = decision->partitions > 1 ? "shared_slots_compact"
                                             : "shared_slots_compact_single";
  {
    uint32_t size = capacity / decision->partitions;
    uint32_t shift = 0;
    while ((1u << shift) < size)
      shift += 1;
    decision->slot_partition_shift = decision->partitions > 1 ? shift : 0;
  }
  /* Order-preserving slot: only when the inputs are sorted by key *and* the table
   * has room for every key, because slot = key & mask wraps and wrapping is what
   * makes chains long. */
  decision->low_hash = 0;
  if (inputs->keys_sorted &&
      (uint64_t)capacity * AIGEN_POLICY_LOW_HASH_MIN_SLACK_DEN >=
          inputs->groups_estimate * AIGEN_POLICY_LOW_HASH_MIN_SLACK_NUM)
    decision->low_hash = 1;
  decision->reason = decision->partitions > 1
                         ? "groups and slots justify slot-range owners"
                         : "one owner: the table is below the measured "
                           "partitioning threshold";
  /* The fused-clear contract measured non-negative at both scales (7.7% at SF1,
   * 1.5% at SF2, feedback/0039), so the policy names the fused arm: it is the
   * compact arm plus a cheaper reset. */
  if (decision->partitions > 1)
    snprintf(decision->candidate, sizeof decision->candidate,
             "shared%u_slots%s_fused%s", decision->partitions,
             decision->compact_sums ? "_compact" : "",
             decision->low_hash ? "_lowhash" : "");
  else
    snprintf(decision->candidate, sizeof decision->candidate, "single_slots");
  return 1;
}
