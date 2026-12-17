/* Join harness: load two tables, run the reference pipeline, time it.
 *
 * The generated kernel for joins is the next milestone; this driver exists so the
 * pipeline stage that *is* implemented -- plan validation, the hash join, the
 * answer digest -- is measured and gated now, against DuckDB, on the same data.
 * It also fixes the ABI the generated kernel will have to satisfy.
 */

#include "aigen_join.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
  return plan;
}

int main(int argc, char **argv) {
  const char *build_path = NULL;
  const char *probe_path = NULL;
  int repeats = 5;
  uint32_t capacity = 1u << 20;
  aigen_dataset build;
  aigen_dataset probe;
  aigen_join_plan plan;
  aigen_join_layout layout;
  aigen_join_group *groups;
  aigen_join_stats stats;
  aigen_join_group *copy;
  char err[512] = {0};
  char answer[512];
  uint64_t digest;
  uint64_t *samples;
  int run;

  for (int index = 1; index < argc; ++index) {
    if (strcmp(argv[index], "--capacity") == 0 && index + 1 < argc)
      capacity = (uint32_t)strtoul(argv[++index], NULL, 10);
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
  plan = q3_plan(capacity);
  if (aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) !=
      AIGEN_OK) {
    fprintf(stderr, "plan: %s\n", err);
    aigen_dataset_close(&build);
    aigen_dataset_close(&probe);
    return 1;
  }

  groups = calloc(capacity, sizeof *groups);
  copy = calloc(capacity, sizeof *copy);
  samples = calloc((size_t)repeats, sizeof *samples);
  if (groups == NULL || copy == NULL || samples == NULL) {
    fprintf(stderr, "out of memory (capacity %u needs %zu bytes)\n", capacity,
            (size_t)capacity * (sizeof *groups + sizeof *copy));
    return 1;
  }

  if (aigen_join_reference(&plan, &build, &probe, groups, &stats, err,
                           sizeof err) != AIGEN_OK) {
    fprintf(stderr, "reference: %s\n", err);
    return 1;
  }
  memcpy(copy, groups, capacity * sizeof *copy);
  digest = aigen_join_top_digest(copy, capacity, 10, answer, sizeof answer);
  fprintf(stderr, "answer: %s\n", answer);

  for (run = 0; run < repeats; ++run) {
    const uint64_t start = now_ns();
    memset(groups, 0, capacity * sizeof *groups);
    aigen_join_reference(&plan, &build, &probe, groups, &stats, err,
                         sizeof err);
    samples[run] = now_ns() - start;
  }
  qsort(samples, (size_t)repeats, sizeof *samples, cmp_u64);

  printf("{\"schema\":1,\"query\":\"q3\",\"build_rows\":%llu,"
         "\"probe_rows\":%llu,\"capacity\":%u,\"groups\":%llu,"
         "\"joined_rows\":%llu,\"median_ns\":%llu,\"best_ns\":%llu,"
         "\"digest\":\"%016llx\",\"answer\":\"%s\",\"arm\":\"reference\"}\n",
         (unsigned long long)build.rows, (unsigned long long)probe.rows,
         capacity, (unsigned long long)stats.groups,
         (unsigned long long)stats.joined_rows,
         (unsigned long long)samples[repeats / 2],
         (unsigned long long)samples[0], (unsigned long long)digest, answer);
  fprintf(stderr,
          "join: build=%llu probe=%llu groups=%llu joined=%llu median=%.2f ms\n",
          (unsigned long long)build.rows, (unsigned long long)probe.rows,
          (unsigned long long)stats.groups,
          (unsigned long long)stats.joined_rows,
          (double)samples[repeats / 2] / 1e6);

  free(groups);
  free(copy);
  free(samples);
  aigen_dataset_close(&build);
  aigen_dataset_close(&probe);
  return 0;
}
