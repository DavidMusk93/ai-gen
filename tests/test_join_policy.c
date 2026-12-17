/* The policy is a function of measured properties, so its cases are the measured
 * scales: SF1 and SF2 receipts decided the shape, the memory cases decide refuse
 * or degrade. A policy test that only asserted "it returns something" would pass
 * with any rule at all. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "aigen_join_policy.h"

static int failures;

static void check_shape(const char *label, aigen_join_inputs inputs,
                        const char *shape, uint32_t partitions,
                        uint32_t capacity) {
  aigen_join_decision decision;
  if (!aigen_join_choose(&inputs, &decision)) {
    printf("FAIL %s: no decision\n", label);
    failures += 1;
    return;
  }
  if (strcmp(decision.shape, shape) != 0 || decision.partitions != partitions ||
      decision.table_capacity != capacity) {
    printf("FAIL %s: shape=%s partitions=%u capacity=%u (expected %s/%u/%u)\n",
           label, decision.shape, decision.partitions, decision.table_capacity,
           shape, partitions, capacity);
    failures += 1;
    return;
  }
  printf("case %s: %s x%u capacity=%u table=%.1f MB\n", label, decision.shape,
         decision.partitions, decision.table_capacity,
         (double)decision.table_bytes / (1024.0 * 1024.0));
}

/* `--groups N --cores N --mem N --aggs N --carried N` prints the decision as JSON
 * instead of running the cases, so scripts/check_policy.py can compare it with a
 * grid receipt. The rule lives in one place: this binary. */
static int emit(const char *flag, uint64_t *value, int argc, char **argv) {
  int index;
  for (index = 1; index + 1 < argc; ++index)
    if (strcmp(argv[index], flag) == 0) {
      *value = strtoull(argv[index + 1], NULL, 10);
      return 1;
    }
  return 0;
}

int main(int argc, char **argv) {
  const uint64_t gib = 1024ull * 1024ull * 1024ull;
  aigen_join_inputs inputs;
  aigen_join_decision decision;

  if (argc > 1) {
    memset(&inputs, 0, sizeof inputs);
    if (!emit("--groups", &inputs.groups_estimate, argc, argv) ||
        !emit("--cores", (uint64_t *)&inputs.cores, argc, argv)) {
      fprintf(stderr, "usage: %s --groups N --cores N [--mem N] [--aggs N] "
                      "[--carried N]\n", argv[0]);
      return 2;
    }
    {
      uint64_t mem = 2 * gib;
      uint64_t aggs = 1;
      uint64_t carried = 2;
      emit("--mem", &mem, argc, argv);
      emit("--aggs", &aggs, argc, argv);
      emit("--carried", &carried, argc, argv);
      inputs.mem_available_bytes = mem;
      inputs.aggregate_count = (uint32_t)aggs;
      inputs.carried_count = (uint32_t)carried;
    }
    if (!aigen_join_choose(&inputs, &decision)) {
      printf("{\"decided\":false}\n");
      return 0;
    }
    printf("{\"decided\":true,\"candidate\":\"%s\",\"shape\":\"%s\","
           "\"partitions\":%u,\"capacity\":%u,\"table_bytes\":%llu,"
           "\"reason\":\"%s\"}\n", decision.candidate,
           decision.shape, decision.partitions, decision.table_capacity,
           (unsigned long long)decision.table_bytes, decision.reason);
    return 0;
  }

  /* SF1 measured: 726,663 groups, capacity 1,048,576, four owners (feedback/0030).
   * Inputs carry the *estimate*, which is what a real caller has. */
  check_shape("sf1-4-cores",
              (aigen_join_inputs){.build_rows = 1500000,
                                  .probe_rows = 6001215,
                                  .groups_estimate = 700000,
                                  .mem_available_bytes = 2 * gib,
                                  .aggregate_count = 1,
                                  .carried_count = 2,
                                  .cores = 4},
              "shared_slots_compact", 4, 1048576);

  /* SF2 measured: 1,455,819 groups, capacity 2,097,152, four owners
   * (feedback/0032, feedback/0033). */
  check_shape("sf2-4-cores",
              (aigen_join_inputs){.build_rows = 3000000,
                                  .probe_rows = 12000000,
                                  .groups_estimate = 1400000,
                                  .mem_available_bytes = 2 * gib,
                                  .aggregate_count = 1,
                                  .carried_count = 2,
                                  .cores = 4},
              "shared_slots_compact", 4, 2097152);

  /* A tiny group count must not pay for a barrier (below the measured
   * partitioning threshold). */
  check_shape("sf0.1-single",
              (aigen_join_inputs){.build_rows = 150000,
                                  .probe_rows = 600121,
                                  .groups_estimate = 20000,
                                  .mem_available_bytes = 2 * gib,
                                  .aggregate_count = 1,
                                  .carried_count = 2,
                                  .cores = 4},
              "shared_slots_compact_single", 1, 32768);

  /* Memory decides before cardinality does: the same groups that fit in 2 GiB
   * must be refused when the host is nearly full (the "memory moves" case). */
  check_shape("sf2-memory-tight",
              (aigen_join_inputs){.build_rows = 3000000,
                                  .probe_rows = 12000000,
                                  .groups_estimate = 1400000,
                                  .mem_available_bytes = 64 * 1024 * 1024,
                                  .aggregate_count = 1,
                                  .carried_count = 2,
                                  .cores = 4},
              "reject", 0, 2097152);

  /* Two cores must not be handed four owners. */
  check_shape("sf2-2-cores",
              (aigen_join_inputs){.build_rows = 3000000,
                                  .probe_rows = 12000000,
                                  .groups_estimate = 1400000,
                                  .mem_available_bytes = 2 * gib,
                                  .aggregate_count = 1,
                                  .carried_count = 2,
                                  .cores = 2},
              "shared_slots_compact", 2, 2097152);

  /* Sorted inputs with room to spare pick the order-preserving slot; unsorted
   * inputs never do, because slot = key & mask would wrap and lengthen chains. */
  {
    aigen_join_decision decision;
    aigen_join_inputs sorted = {.build_rows = 1500000,
                                .probe_rows = 6001215,
                                .groups_estimate = 1400000,
                                .mem_available_bytes = 2 * gib,
                                .aggregate_count = 1,
                                .carried_count = 2,
                                .cores = 4,
                                .keys_sorted = 1};
    aigen_join_inputs unsorted = sorted;
    unsorted.keys_sorted = 0;
    if (!aigen_join_choose(&sorted, &decision) || !decision.low_hash) {
      printf("FAIL sorted-keys: expected low_hash\n");
      failures += 1;
    } else {
      printf("case sorted-keys: %s\n", decision.candidate);
    }
    if (!aigen_join_choose(&unsorted, &decision) || decision.low_hash) {
      printf("FAIL unsorted-keys: low_hash must stay off\n");
      failures += 1;
    } else {
      printf("case unsorted-keys: %s\n", decision.candidate);
    }
  }

  /* Unknown inputs are not guessed: no groups, no cores, no decision. */
  {
    aigen_join_decision decision;
    if (aigen_join_choose(&(aigen_join_inputs){.cores = 4}, &decision)) {
      printf("FAIL empty-inputs: produced a decision without groups\n");
      failures += 1;
    } else {
      printf("case empty-inputs: refused to decide\n");
    }
  }

  if (failures != 0) {
    printf("ai-gen join policy gates FAILED: %d case(s)\n", failures);
    return 1;
  }
  printf("{\"status\":\"passed\",\"cases\":8}\n");
  return 0;
}
