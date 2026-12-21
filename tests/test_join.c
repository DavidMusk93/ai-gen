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
  const int32_t order_custkey[4] = {10, 20, 30, 40};
  const int32_t line_key[6] = {1, 2, 4, 4, 9, 3};
  const int32_t ship_date[6] = {500, 600, 700, 800, 900, 1000};
  const double price[6] = {10.0, 20.0, 30.0, 40.0, 50.0, 60.0};
  const double discount[6] = {0.1, 0.2, 0.0, 0.5, 0.0, 0.1};
  const char *build_names[4] = {"o_orderkey", "o_orderdate", "o_shippriority",
                                "o_custkey"};
  const aigen_column_type build_types[4] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_I32, AIGEN_TYPE_I32};
  const void *build_data[4] = {order_key, order_date, priority, order_custkey};
  const uint64_t build_bytes[4] = {sizeof order_key, sizeof order_date,
                                   sizeof priority, sizeof order_custkey};
  const char *probe_names[4] = {"l_orderkey", "l_shipdate", "l_extendedprice",
                                "l_discount"};
  const aigen_column_type probe_types[4] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_F64, AIGEN_TYPE_F64};
  const void *probe_data[4] = {line_key, ship_date, price, discount};
  const uint64_t probe_bytes[4] = {sizeof line_key, sizeof ship_date,
                                   sizeof price, sizeof discount};
  return write_table(build_path, build_names, build_types, build_data,
                     build_bytes, 4, 4) &&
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
  plan.carried_columns[2] = "o_custkey";
  plan.carried_count = 3;
  plan.table_capacity = capacity;
  return plan;
}

static int make_semi_tables(const char *build_path, const char *probe_path,
                            const char *customer_path) {
  const int32_t order_key[4] = {1, 2, 3, 4};
  const int32_t order_custkey[4] = {10, 20, 30, 40};
  const int32_t order_date[4] = {100, 200, 300, 400};
  const int32_t priority[4] = {0, 1, 2, 3};
  const int32_t line_key[6] = {1, 2, 3, 4, 4, 9};
  const int32_t ship_date[6] = {500, 600, 700, 800, 900, 1000};
  const double price[6] = {10.0, 20.0, 30.0, 40.0, 50.0, 60.0};
  const double discount[6] = {0.1, 0.2, 0.0, 0.5, 0.0, 0.1};
  const int32_t customer_key[4] = {10, 20, 30, 50};
  const int8_t customer_segment[4] = {'B', 'A', 'B', 'B'};
  const double customer_score[4] = {1.5, 2.5, 3.5, 4.5};
  const char *build_names[4] = {"o_orderkey", "o_custkey", "o_orderdate",
                                "o_shippriority"};
  const aigen_column_type build_types[4] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_I32, AIGEN_TYPE_I32};
  const void *build_data[4] = {order_key, order_custkey, order_date, priority};
  const uint64_t build_bytes[4] = {sizeof order_key, sizeof order_custkey,
                                   sizeof order_date, sizeof priority};
  const char *probe_names[4] = {"l_orderkey", "l_shipdate", "l_extendedprice",
                                "l_discount"};
  const aigen_column_type probe_types[4] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_F64, AIGEN_TYPE_F64};
  const void *probe_data[4] = {line_key, ship_date, price, discount};
  const uint64_t probe_bytes[4] = {sizeof line_key, sizeof ship_date,
                                   sizeof price, sizeof discount};
  const char *customer_names[3] = {"c_custkey", "c_mktsegment", "c_score"};
  const aigen_column_type customer_types[3] = {AIGEN_TYPE_I32, AIGEN_TYPE_I8,
                                               AIGEN_TYPE_F64};
  const void *customer_data[3] = {customer_key, customer_segment,
                                  customer_score};
  const uint64_t customer_bytes[3] = {sizeof customer_key,
                                      sizeof customer_segment,
                                      sizeof customer_score};
  return write_table(build_path, build_names, build_types, build_data,
                     build_bytes, 4, 4) &&
         write_table(probe_path, probe_names, probe_types, probe_data,
                     probe_bytes, 6, 4) &&
         write_table(customer_path, customer_names, customer_types,
                     customer_data, customer_bytes, 4, 3);
}

static int semi_has_key(const aigen_join_semi *semi, int32_t key) {
  const int64_t offset = (int64_t)key - semi->key_min;
  if (offset < 0 || (uint64_t)offset >= semi->key_count)
    return 0;
  return (int)((semi->bits[(uint64_t)offset >> 6] >>
                ((uint64_t)offset & 63)) &
               1u);
}

static int case_semi_filter(void) {
  const char *build_path = "build/test_join_semi_build.aigen";
  const char *probe_path = "build/test_join_semi_probe.aigen";
  const char *customer_path = "build/test_join_semi_customer.aigen";
  aigen_dataset build;
  aigen_dataset probe;
  aigen_dataset customer;
  aigen_join_plan plan;
  aigen_join_layout layout;
  aigen_join_semi semi;
  aigen_predicate segment = {.column = "c_mktsegment",
                             .op = AIGEN_CMP_EQ,
                             .value_int = 'B'};
  aigen_join_group *groups;
  aigen_join_stats stats;
  char err[512] = {0};
  uint32_t slot;

  CHECK(make_semi_tables(build_path, probe_path, customer_path),
        "semi synthetic tables written");
  CHECK(aigen_dataset_open(build_path, &build, err, sizeof err) == AIGEN_OK,
        err);
  CHECK(aigen_dataset_open(probe_path, &probe, err, sizeof err) == AIGEN_OK,
        err);
  CHECK(aigen_dataset_open(customer_path, &customer, err, sizeof err) ==
            AIGEN_OK,
        err);
  memset(&semi, 0, sizeof semi);
  CHECK(aigen_join_semi_prepare(&customer, "c_custkey", &segment, 1, &semi,
                                err, sizeof err) == AIGEN_OK,
        err);
  CHECK(semi.key_min == 10 && semi.key_count == 41 &&
            semi.sequential_keys == 0,
        "semi membership covers the qualifying key range");
  CHECK(semi_has_key(&semi, 10) && !semi_has_key(&semi, 20) &&
            semi_has_key(&semi, 30) && !semi_has_key(&semi, 40) &&
            semi_has_key(&semi, 50),
        "semi bits match the i8 segment predicate");
  CHECK(aigen_join_semi_fill(&customer, "c_custkey", &segment, 1, &semi, err,
                             sizeof err) == AIGEN_OK,
        err);
  {
    aigen_predicate key_bound = {.column = "c_custkey",
                                 .op = AIGEN_CMP_LE,
                                 .value_int = 30};
    aigen_predicate score_bound = {.column = "c_score",
                                   .op = AIGEN_CMP_GT,
                                   .value_f64 = 2.0};
    aigen_predicate both[2] = {segment, key_bound};
    aigen_join_semi other;
    memset(&other, 0, sizeof other);
    CHECK(aigen_join_semi_prepare(&customer, "c_custkey", &key_bound, 1, &other,
                                  err, sizeof err) == AIGEN_OK,
          err);
    CHECK(semi_has_key(&other, 10) && semi_has_key(&other, 20) &&
              semi_has_key(&other, 30) && !semi_has_key(&other, 50),
          "semi bits match the i32 predicate");
    aigen_join_semi_release(&other);
    memset(&other, 0, sizeof other);
    CHECK(aigen_join_semi_prepare(&customer, "c_custkey", &score_bound, 1,
                                  &other, err, sizeof err) == AIGEN_OK,
          err);
    CHECK(!semi_has_key(&other, 10) && semi_has_key(&other, 20) &&
              semi_has_key(&other, 30) && semi_has_key(&other, 50),
          "semi bits match the f64 predicate");
    aigen_join_semi_release(&other);
    memset(&other, 0, sizeof other);
    CHECK(aigen_join_semi_prepare(&customer, "c_custkey", both, 2, &other, err,
                                  sizeof err) == AIGEN_OK,
          err);
    CHECK(semi_has_key(&other, 10) && !semi_has_key(&other, 20) &&
              semi_has_key(&other, 30) && !semi_has_key(&other, 50),
          "semi bits match conjunctive predicates");
    aigen_join_semi_release(&other);
  }

  plan = plan_for(1024);
  plan.sorted_merge = 1;
  plan.merge_clean = 1;
  plan.partition_count = 1;
  plan.semi_filter = 1;
  plan.semi_key_column = "o_custkey";
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_OK,
        err);
  plan.defer_group_accum = 1;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_OK,
        err);
  plan.sorted_merge = 0;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "deferred group accumulators require sorted merge");
  plan.sorted_merge = 1;
  plan.defer_group_accum = 1;
  plan.block_pass_buffer = 1;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "deferred accumulators exclude block-end pass buffering");
  plan.block_pass_buffer = 0;
  plan.defer_group_accum = 0;
  plan.probe_skip_block = 8;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_OK,
        err);
  plan.probe_skip_block = 1;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "probe skip block rejects a single-row block");
  plan.probe_skip_block = 8;
  plan.skip_mask = 1;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "probe skip block excludes skip mask compaction");
  plan.skip_mask = 0;
  plan.sorted_merge = 0;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "probe skip block requires sorted merge");
  plan.sorted_merge = 1;
  plan.probe_skip_block = 8;
  plan.probe_skip_binary = 1;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_OK,
        err);
  plan.probe_skip_block = 6;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "binary probe skip tail requires a power-of-two block");
  plan.probe_skip_block = 0;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "binary probe skip tail requires a block");
  plan.probe_skip_binary = 0;
  plan.probe_skip_block = 8;
  plan.match_prefetch = 1;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "match prefetch requires binary probe skip tail");
  plan.match_prefetch = 0;
  plan.probe_skip_block = 0;
  plan.build_mask = 1;
  plan.build_mask_fast = 1;
  plan.build_mask_vec = 1;
  plan.semi_filter_vec = 1;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_OK,
        err);
  plan.build_mask_vec = 0;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "vector semi filter requires vector build mask");
  plan.build_mask_vec = 1;
  plan.semi_filter_vec = 0;
  plan.build_mask = 0;
  plan.build_mask_fast = 0;
  plan.build_mask_vec = 0;
  groups = calloc(plan.table_capacity, sizeof *groups);
  CHECK(groups != NULL, "semi table allocated");
  CHECK(aigen_join_reference_semi(&plan, &build, &probe, &semi, groups, &stats,
                                  err, sizeof err) == AIGEN_OK,
        err);
  /* Order 2 is filtered by the customer segment, order 4 by the date bound. */
  CHECK(stats.groups == 2, "two groups survive the semi and date filters");
  CHECK(stats.joined_rows == 2, "two line items join surviving orders");
  for (slot = 0; slot < plan.table_capacity; ++slot) {
    if (groups[slot].key == 1)
      CHECK(groups[slot].sums[0] == 9.0, "order 1 revenue");
    if (groups[slot].key == 3) {
      CHECK(groups[slot].sums[0] == 30.0, "order 3 revenue");
      CHECK(groups[slot].carried[0] == 300, "order 3 carried date");
    }
    CHECK(groups[slot].key != 2, "semi-filtered order has no group");
  }
  CHECK(aigen_join_reference_semi(&plan, &build, &probe, NULL, groups, &stats,
                                  err, sizeof err) == AIGEN_INVALID,
        "semi plan refuses a missing membership set");
  plan.sorted_merge = 0;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "semi filter requires sorted merge");
  plan.sorted_merge = 1;
  plan.semi_key_column = "o_missing";
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "semi filter refuses an absent build key column");
  aigen_join_semi_release(&semi);
  {
    aigen_join_semi bad_semi;
    memset(&bad_semi, 0, sizeof bad_semi);
    CHECK(aigen_join_semi_prepare(&customer, "c_mktsegment", &segment, 1,
                                  &bad_semi, err, sizeof err) == AIGEN_INVALID,
          "semi inner key must be i32");
    aigen_join_semi_release(&bad_semi);
  }
  {
    const char *seq_path = "build/test_join_semi_seq.aigen";
    const int32_t seq_key[4] = {100, 101, 102, 103};
    const int8_t seq_segment[4] = {'B', 'A', 'B', 'B'};
    const char *seq_names[2] = {"c_custkey", "c_mktsegment"};
    const aigen_column_type seq_types[2] = {AIGEN_TYPE_I32, AIGEN_TYPE_I8};
    const void *seq_data[2] = {seq_key, seq_segment};
    const uint64_t seq_bytes[2] = {sizeof seq_key, sizeof seq_segment};
    aigen_dataset seq;
    aigen_join_semi seq_semi;
    CHECK(write_table(seq_path, seq_names, seq_types, seq_data, seq_bytes, 4,
                      2),
          "sequential semi table written");
    CHECK(aigen_dataset_open(seq_path, &seq, err, sizeof err) == AIGEN_OK,
          err);
    memset(&seq_semi, 0, sizeof seq_semi);
    CHECK(aigen_join_semi_prepare(&seq, "c_custkey", &segment, 1, &seq_semi,
                                  err, sizeof err) == AIGEN_OK,
          err);
    CHECK(seq_semi.sequential_keys == 1 && seq_semi.key_min == 100 &&
              seq_semi.key_count == 4,
          "sequential key range and flag");
    CHECK(semi_has_key(&seq_semi, 100) && !semi_has_key(&seq_semi, 101) &&
              semi_has_key(&seq_semi, 102) && semi_has_key(&seq_semi, 103),
          "sequential scratch path bits");
    aigen_join_semi_release(&seq_semi);
    aigen_dataset_close(&seq);
    remove(seq_path);
  }
  free(groups);
  aigen_dataset_close(&build);
  aigen_dataset_close(&probe);
  aigen_dataset_close(&customer);
  remove(build_path);
  remove(probe_path);
  remove(customer_path);
  return 0;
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
  CHECK(layout.carried_count == 3, "three carried columns resolved");
  {
    uint64_t passing = 0;
    CHECK(aigen_join_count_build_passing(&plan, &build, &layout, &passing) ==
              AIGEN_OK &&
              passing == 3,
          "build passing count matches the three kept orders");
  }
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
      CHECK(groups[slot].carried[2] == 30, "carried customer key");
    }
    CHECK(groups[slot].key != 4, "a build-filtered order has no group");
  }
  digest = aigen_join_top_digest(groups, plan.table_capacity, 10, answer,
                                 sizeof answer);
  CHECK(digest != 0, "top digest computed");
  CHECK(strstr(answer, "3:54.000000") != NULL,
        "the top row is the highest revenue order");

  /* Carried-column gate: order 3 (carried date 300) accumulates the gated sum,
   * orders 1 and 2 keep zero in that slot. */
  memset(groups, 0, plan.table_capacity * sizeof *groups);
  plan = plan_for(1024);
  plan.aggregates[2].kind = AIGEN_AGG_SUM;
  plan.aggregates[2].value = plan.aggregates[0].value;
  plan.aggregates[2].gate_column = "o_orderdate";
  plan.aggregates[2].gate_op = AIGEN_CMP_EQ;
  plan.aggregates[2].gate_value = 300;
  plan.aggregate_count = 3;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_OK,
        err);
  CHECK(layout.aggregate_gate_count == 1 &&
            layout.aggregate_gate_carried[2] == 0,
        "gate resolves to carried column 0");
  CHECK(aigen_join_reference(&plan, &build, &probe, groups, &stats, err,
                             sizeof err) == AIGEN_OK,
        err);
  for (slot = 0; slot < plan.table_capacity; ++slot) {
    if (groups[slot].key == 1 || groups[slot].key == 2)
      CHECK(groups[slot].sums[2] == 0.0, "ungated groups skip gated sum");
    if (groups[slot].key == 3)
      CHECK(groups[slot].sums[2] == 54.0, "gated group accumulates sum");
  }
  plan.aggregates[2].gate_column = "missing_carried";
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) !=
            AIGEN_OK,
        "missing carried gate column is refused");
  plan = plan_for(1024);
  plan.aggregates[1].gate_column = "o_orderdate";
  plan.aggregates[1].gate_op = AIGEN_CMP_EQ;
  plan.aggregates[1].gate_value = 300;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) !=
            AIGEN_OK,
        "gated COUNT aggregate is refused");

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

static int case_rhs_predicate(void) {
  const char *build_path = "build/test_join_rhs_build.aigen";
  const char *probe_path = "build/test_join_rhs_probe.aigen";
  const int32_t order_key[3] = {1, 2, 3};
  const int32_t order_date[3] = {60, 200, 300};
  const int32_t priority[3] = {49, 50, 49};
  const int32_t line_key[6] = {1, 1, 2, 3, 3, 9};
  const int32_t commit_date[6] = {10, 50, 10, 40, 10, 5};
  const int32_t receipt_date[6] = {20, 40, 20, 30, 30, 10};
  const int8_t shipmode[6] = {'A', 'B', 'A', 'A', 'B', 'A'};
  const char *build_names[3] = {"o_orderkey", "o_orderdate", "o_orderpriority"};
  const aigen_column_type build_types[3] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_I32};
  const void *build_data[3] = {order_key, order_date, priority};
  const uint64_t build_bytes[3] = {sizeof order_key, sizeof order_date,
                                   sizeof priority};
  const char *probe_names[4] = {"l_orderkey", "l_commitdate", "l_receiptdate",
                                "l_shipmode"};
  const aigen_column_type probe_types[4] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_I32, AIGEN_TYPE_I8};
  const void *probe_data[4] = {line_key, commit_date, receipt_date, shipmode};
  const uint64_t probe_bytes[4] = {sizeof line_key, sizeof commit_date,
                                   sizeof receipt_date, sizeof shipmode};
  aigen_dataset build;
  aigen_dataset probe;
  aigen_join_plan plan;
  aigen_join_layout layout;
  aigen_join_group *groups;
  aigen_join_stats stats;
  char err[512] = {0};
  uint32_t slot;

  CHECK(write_table(build_path, build_names, build_types, build_data,
                    build_bytes, 3, 3),
        "rhs build table written");
  CHECK(write_table(probe_path, probe_names, probe_types, probe_data,
                    probe_bytes, 6, 4),
        "rhs probe table written");
  CHECK(aigen_dataset_open(build_path, &build, err, sizeof err) == AIGEN_OK,
        err);
  CHECK(aigen_dataset_open(probe_path, &probe, err, sizeof err) == AIGEN_OK,
        err);
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_orderkey";
  plan.build.predicates[0].column = "o_orderdate";
  plan.build.predicates[0].op = AIGEN_CMP_GE;
  plan.build.predicates[0].value_int = 100;
  plan.build.predicates[1].column = "o_orderdate";
  plan.build.predicates[1].op = AIGEN_CMP_LT;
  plan.build.predicates[1].value_int = 400;
  plan.build.predicate_count = 2;
  plan.probe.key_column = "l_orderkey";
  plan.probe.predicates[0].column = "l_commitdate";
  plan.probe.predicates[0].op = AIGEN_CMP_LT;
  plan.probe.predicates[0].right_column = "l_receiptdate";
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 1;
  plan.carried_columns[0] = "o_orderpriority";
  plan.carried_count = 1;
  plan.table_capacity = 1024;
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_OK,
        err);
  CHECK(layout.build_predicate_count == 2, "two build predicates resolved");
  CHECK(layout.probe_predicate_rhs[0] != NULL &&
            strcmp(layout.probe_predicate_rhs[0]->name, "l_receiptdate") == 0,
        "probe rhs column resolved");
  groups = calloc(plan.table_capacity, sizeof *groups);
  CHECK(groups != NULL, "rhs groups allocated");
  CHECK(aigen_join_reference(&plan, &build, &probe, groups, &stats, err,
                             sizeof err) == AIGEN_OK,
        err);
  CHECK(stats.groups == 2, "only orders 2 and 3 pass the date range");
  CHECK(stats.joined_rows == 2, "one qualifying lineitem per surviving order");
  for (slot = 0; slot < plan.table_capacity; ++slot) {
    if (groups[slot].key == 2) {
      CHECK(groups[slot].count == 1, "order 2 qualifies once");
      CHECK(groups[slot].carried[0] == 50, "order 2 priority");
    }
    if (groups[slot].key == 3) {
      CHECK(groups[slot].count == 1, "order 3 qualifies once");
      CHECK(groups[slot].carried[0] == 49, "order 3 priority");
    }
    CHECK(groups[slot].key != 1, "date-filtered order is absent");
  }
  plan.probe.predicates[0].right_column = "l_missing";
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "absent probe rhs column is refused");
  plan.probe.predicates[0].right_column = "l_shipmode";
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "mismatched probe predicate column types are refused");
  plan.probe.predicates[0].right_column = NULL;
  plan.build.predicates[0].right_column = "o_missing";
  CHECK(aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) ==
            AIGEN_INVALID,
        "absent build rhs column is refused");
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
  failures += case_semi_filter();
  failures += case_rhs_predicate();
  if (failures != 0) {
    printf("ai-gen join gates FAILED: %d case(s)\n", failures);
    return 1;
  }
  printf("{\"status\":\"passed\",\"cases\":3}\n");
  return 0;
}
