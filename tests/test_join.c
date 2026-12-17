/* Join gates: validation refusals and the reference pipeline.
 *
 * The generated kernel for joins is the next milestone; these gates make the
 * semantics it must reproduce explicit, and they are cheap enough to run under
 * Fil-C.
 */

#include "aigen_join.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(condition, message)                                              \
  do {                                                                         \
    if (!(condition)) {                                                        \
      printf("FAIL %d %s\n", __LINE__, message);                               \
      return 1;                                                                \
    }                                                                          \
  } while (0)

/* Two synthetic tables, written in the public container format. */
static int write_table(const char *path, const char *const *names,
                       const aigen_column_type *types, const void *const *data,
                       const uint64_t *bytes, size_t rows, size_t columns) {
  const uint64_t descriptor_offset = 48;
  uint64_t payload_offset = descriptor_offset + 56 * columns;
  uint64_t offset;
  FILE *file;
  size_t index;

  payload_offset = (payload_offset + 63) / 64 * 64;
  file = fopen(path, "wb");
  if (file == NULL)
    return 0;
  fwrite("AIGENv1\0", 1, 8, file);
  fwrite(&(uint32_t){1}, 4, 1, file);
  fwrite(&(uint32_t){columns}, 4, 1, file);
  fwrite(&rows, 8, 1, file);
  fwrite(&descriptor_offset, 8, 1, file);
  fwrite(&payload_offset, 8, 1, file);
  fwrite(&(uint64_t){0}, 8, 1, file);
  offset = payload_offset;
  for (index = 0; index < columns; ++index) {
    char name[24] = {0};
    const uint32_t element = types[index] == AIGEN_TYPE_F64   ? 8
                             : types[index] == AIGEN_TYPE_I32 ? 4
                                                              : 1;
    snprintf(name, sizeof name, "%s", names[index]);
    fwrite(name, 1, 24, file);
    fwrite(&types[index], 4, 1, file);
    fwrite(&element, 4, 1, file);
    fwrite(&offset, 8, 1, file);
    fwrite(&bytes[index], 8, 1, file);
    fwrite(&(uint64_t){0}, 8, 1, file);
    offset += bytes[index];
    offset = (offset + 63) / 64 * 64;
  }
  for (index = 0; index < columns; ++index) {
    fseek(file, (long)(payload_offset + (index == 0 ? 0 : 0)), SEEK_SET);
  }
  offset = payload_offset;
  for (index = 0; index < columns; ++index) {
    fseek(file, (long)offset, SEEK_SET);
    fwrite(data[index], 1, (size_t)bytes[index], file);
    offset += bytes[index];
    offset = (offset + 63) / 64 * 64;
  }
  fclose(file);
  (void)rows;
  return 1;
}

/* build: 4 orders, keys 1..4, dates 100..400, priority 0.
 * probe: 6 line items over orders 1,2,4,4,9,3 with prices and discounts. */
static int make_tables(const char *build_path, const char *probe_path) {
  const int32_t order_key[4] = {1, 2, 3, 4};
  const int32_t order_date[4] = {100, 200, 300, 400};
  const int32_t priority[4] = {0, 1, 2, 3};
  const int32_t line_key[6] = {1, 2, 4, 4, 9, 3};
  const int32_t ship_date[6] = {500, 600, 700, 800, 900, 1000};
  const double price[6] = {10.0, 20.0, 30.0, 40.0, 50.0, 60.0};
  const double discount[6] = {0.1, 0.2, 0.0, 0.5, 0.0, 0.1};
  const char *build_names[3] = {"o_orderkey", "o_orderdate", "o_shippriority"};
  const aigen_column_type build_types[3] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_I32};
  const void *build_data[3] = {order_key, order_date, priority};
  const uint64_t build_bytes[3] = {sizeof order_key, sizeof order_date,
                                   sizeof priority};
  const char *probe_names[4] = {"l_orderkey", "l_shipdate", "l_extendedprice",
                                "l_discount"};
  const aigen_column_type probe_types[4] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_F64, AIGEN_TYPE_F64};
  const void *probe_data[4] = {line_key, ship_date, price, discount};
  const uint64_t probe_bytes[4] = {sizeof line_key, sizeof ship_date,
                                   sizeof price, sizeof discount};
  return write_table(build_path, build_names, build_types, build_data,
                     build_bytes, 4, 3) &&
         write_table(probe_path, probe_names, probe_types, probe_data,
                     probe_bytes, 6, 4);
}

static aigen_join_plan plan_for(uint32_t capacity) {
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
  plan.build.predicates[0].value_int = 350; /* keeps orders 1..3 */
  plan.build.predicate_count = 1;
  plan.probe.key_column = "l_orderkey";
  plan.probe.predicates[0].column = "l_shipdate";
  plan.probe.predicates[0].op = AIGEN_CMP_GT;
  plan.probe.predicates[0].value_int = 0;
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

static int case_reference(void) {
  const char *build_path = "build/test_join_build.aigen";
  const char *probe_path = "build/test_join_probe.aigen";
  aigen_dataset build;
  aigen_dataset probe;
  aigen_join_plan plan;
  aigen_join_layout layout;
  aigen_join_group *groups;
  aigen_join_stats stats;
  char err[512] = {0};
  char answer[256];
  uint64_t digest;
  uint32_t slot;

  CHECK(make_tables(build_path, probe_path), "synthetic tables written");
  CHECK(aigen_dataset_open(build_path, &build, err, sizeof err) == AIGEN_OK,
        err);
  CHECK(aigen_dataset_open(probe_path, &probe, err, sizeof err) == AIGEN_OK,
        err);
  plan = plan_for(1024);
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_OK,
        err);
  CHECK(layout.build_predicate_count == 1, "one build predicate resolved");
  CHECK(layout.carried_count == 2, "two carried columns resolved");
  CHECK(layout.probe_column_count == 2, "two probe columns used by revenue");

  groups = calloc(plan.table_capacity, sizeof *groups);
  CHECK(groups != NULL, "table allocated");
  CHECK(aigen_join_reference(&plan, &build, &probe, groups, &stats, err,
                             sizeof err) == AIGEN_OK,
        err);
  /* Orders 1, 2 and 3 pass the date filter; 4 is filtered on the build side and
   * 9 has no build row at all. Line items: order1 10*0.9=9, order2 20*0.8=16,
   * order4 (filtered), order4 (filtered), order9 (no build row), order3
   * 60*0.9=54. */
  CHECK(stats.groups == 3, "three groups survive");
  CHECK(stats.joined_rows == 3, "three line items join");
  for (slot = 0; slot < plan.table_capacity; ++slot) {
    if (groups[slot].key == 1)
      CHECK(groups[slot].sums[0] == 9.0, "order 1 revenue");
    if (groups[slot].key == 2)
      CHECK(groups[slot].sums[0] == 16.0, "order 2 revenue");
    if (groups[slot].key == 3) {
      CHECK(groups[slot].sums[0] == 54.0, "order 3 revenue");
      CHECK(groups[slot].carried[0] == 300, "carried order date");
      CHECK(groups[slot].carried[1] == 2, "carried shipping priority");
    }
    CHECK(groups[slot].key != 4, "a build-filtered order has no group");
  }
  digest = aigen_join_top_digest(groups, plan.table_capacity, 10, answer,
                                 sizeof answer);
  CHECK(digest != 0, "top digest computed");
  CHECK(strstr(answer, "3:54.000000") != NULL,
        "the top row is the highest revenue order");

  /* Refusals. */
  plan = plan_for(1000);
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "a non power-of-two capacity is refused");
  plan = plan_for(1024);
  plan.build.key_column = "o_missing";
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "an absent key column is refused");
  plan = plan_for(1024);
  plan.carried_count = AIGEN_JOIN_MAX_CARRIED + 1;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "more carried columns than the ABI allows is refused");

  free(groups);
  aigen_dataset_close(&build);
  aigen_dataset_close(&probe);
  remove(build_path);
  remove(probe_path);
  return 0;
}

int main(void) {
  int failures = 0;
  printf("ai-gen join gates\n");
  failures += case_reference();
  if (failures != 0) {
    printf("ai-gen join gates FAILED: %d case(s)\n", failures);
    return 1;
  }
  printf("{\"status\":\"passed\",\"cases\":1}\n");
  return 0;
}
