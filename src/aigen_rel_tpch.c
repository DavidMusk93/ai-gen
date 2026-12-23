#include "aigen_rel_tpch.h"

#include <stdio.h>
#include <string.h>

static int raw_path(char *out, size_t capacity, const char *directory,
                    const char *name) {
  int written = snprintf(out, capacity, "%s/%s.tsv", directory, name);
  return written > 0 && (size_t)written < capacity;
}

static void define_scan(aigen_rel_plan *plan, uint32_t node,
                        const char *path, const char *table,
                        uint32_t field_count, uint32_t column_count) {
  aigen_rel_node *spec = &plan->node[node];
  memset(spec, 0, sizeof(*spec));
  spec->kind = AIGEN_REL_NODE_SCAN;
  spec->u.scan.path = path;
  spec->u.scan.table_name = table;
  spec->u.scan.field_count = field_count;
  spec->u.scan.column_count = column_count;
}

static void scan_column(aigen_rel_plan *plan, uint32_t node, uint32_t column,
                        const char *name, aigen_rel_type type,
                        uint32_t field) {
  plan->node[node].u.scan.columns[column].name = name;
  plan->node[node].u.scan.columns[column].type = type;
  plan->node[node].u.scan.columns[column].field = field;
}

static void define_filter(aigen_rel_plan *plan, uint32_t node, uint32_t input,
                          uint32_t predicate) {
  aigen_rel_node *spec = &plan->node[node];
  memset(spec, 0, sizeof(*spec));
  spec->kind = AIGEN_REL_NODE_FILTER;
  spec->u.filter.input = input;
  spec->u.filter.predicate = predicate;
}

static void define_join(aigen_rel_plan *plan, uint32_t node,
                        aigen_rel_join_kind kind, uint32_t left,
                        uint32_t right) {
  aigen_rel_node *spec = &plan->node[node];
  memset(spec, 0, sizeof(*spec));
  spec->kind = AIGEN_REL_NODE_JOIN;
  spec->u.join.kind = kind;
  spec->u.join.left = left;
  spec->u.join.right = right;
}

static void join_key(aigen_rel_plan *plan, uint32_t node, uint32_t left_key,
                     uint32_t right_key) {
  uint32_t index = plan->node[node].u.join.key_count++;
  plan->node[node].u.join.left_key[index] = left_key;
  plan->node[node].u.join.right_key[index] = right_key;
}

static void join_map(aigen_rel_plan *plan, uint32_t node, uint8_t side,
                     uint16_t column) {
  uint32_t index = plan->node[node].u.join.map_count++;
  plan->node[node].u.join.out_side[index] = side;
  plan->node[node].u.join.out_column[index] = column;
}

int aigen_rel_q2_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                      size_t capacity) {
  static char paths[5][4096];
  static const char *files[5] = {"region", "nation", "supplier", "part",
                                 "partsupp"};
  memset(plan, 0, sizeof(*plan));
  for (int index = 0; index < 5; ++index)
    if (!raw_path(paths[index], sizeof(paths[index]), raw_dir, files[index])) {
      if (error && capacity)
        snprintf(error, capacity, "q2: raw path too long");
      return 0;
    }

  define_scan(plan, 0, paths[0], "region", 2, 2);
  scan_column(plan, 0, 0, "r_regionkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 0, 1, "r_name", AIGEN_REL_TYPE_STR, 1);
  define_scan(plan, 1, paths[1], "nation", 3, 3);
  scan_column(plan, 1, 0, "n_nationkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 1, 1, "n_name", AIGEN_REL_TYPE_STR, 1);
  scan_column(plan, 1, 2, "n_regionkey", AIGEN_REL_TYPE_I32, 2);
  define_scan(plan, 2, paths[2], "supplier", 7, 7);
  scan_column(plan, 2, 0, "s_suppkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 2, 1, "s_name", AIGEN_REL_TYPE_STR, 1);
  scan_column(plan, 2, 2, "s_address", AIGEN_REL_TYPE_STR, 2);
  scan_column(plan, 2, 3, "s_nationkey", AIGEN_REL_TYPE_I32, 3);
  scan_column(plan, 2, 4, "s_phone", AIGEN_REL_TYPE_STR, 4);
  scan_column(plan, 2, 5, "s_acctbal", AIGEN_REL_TYPE_DEC2, 5);
  scan_column(plan, 2, 6, "s_comment", AIGEN_REL_TYPE_STR, 6);
  define_scan(plan, 3, paths[3], "part", 4, 4);
  scan_column(plan, 3, 0, "p_partkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 3, 1, "p_size", AIGEN_REL_TYPE_I32, 1);
  scan_column(plan, 3, 2, "p_type", AIGEN_REL_TYPE_STR, 2);
  scan_column(plan, 3, 3, "p_mfgr", AIGEN_REL_TYPE_STR, 3);
  define_scan(plan, 4, paths[4], "partsupp", 3, 3);
  scan_column(plan, 4, 0, "ps_partkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 4, 1, "ps_suppkey", AIGEN_REL_TYPE_I32, 1);
  scan_column(plan, 4, 2, "ps_supplycost", AIGEN_REL_TYPE_DEC2, 2);

  uint32_t r_name = aigen_rel_expr_column(plan, 1);
  uint32_t europe =
      aigen_rel_expr_const_str(plan, "EUROPE", (uint32_t)strlen("EUROPE"));
  uint32_t europe_pred =
      aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_EQ, r_name, europe);
  define_filter(plan, 5, 0, europe_pred);

  define_join(plan, 6, AIGEN_REL_JOIN_INNER, 1, 5);
  join_key(plan, 6, aigen_rel_expr_column(plan, 2),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 6, 0, 0);
  join_map(plan, 6, 0, 1);

  define_join(plan, 7, AIGEN_REL_JOIN_INNER, 2, 6);
  join_key(plan, 7, aigen_rel_expr_column(plan, 3),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 7, 0, 0);
  join_map(plan, 7, 0, 1);
  join_map(plan, 7, 0, 2);
  join_map(plan, 7, 0, 4);
  join_map(plan, 7, 0, 5);
  join_map(plan, 7, 0, 6);
  join_map(plan, 7, 1, 1);

  uint32_t p_size = aigen_rel_expr_column(plan, 1);
  uint32_t fifteen = aigen_rel_expr_const_i64(plan, 15);
  uint32_t size_pred =
      aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_EQ, p_size, fifteen);
  uint32_t p_type = aigen_rel_expr_column(plan, 2);
  uint32_t brass =
      aigen_rel_expr_const_str(plan, "BRASS", (uint32_t)strlen("BRASS"));
  uint32_t brass_pred =
      aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_STR_ENDS, p_type, brass);
  uint32_t part_pred =
      aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_AND, size_pred, brass_pred);
  define_filter(plan, 8, 3, part_pred);

  define_join(plan, 9, AIGEN_REL_JOIN_INNER, 4, 8);
  join_key(plan, 9, aigen_rel_expr_column(plan, 0),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 9, 1, 0);
  join_map(plan, 9, 0, 1);
  join_map(plan, 9, 0, 2);
  join_map(plan, 9, 1, 3);

  define_join(plan, 10, AIGEN_REL_JOIN_INNER, 9, 7);
  join_key(plan, 10, aigen_rel_expr_column(plan, 1),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 10, 1, 4);
  join_map(plan, 10, 1, 1);
  join_map(plan, 10, 1, 6);
  join_map(plan, 10, 0, 0);
  join_map(plan, 10, 0, 3);
  join_map(plan, 10, 1, 2);
  join_map(plan, 10, 1, 3);
  join_map(plan, 10, 1, 5);
  join_map(plan, 10, 0, 2);

  aigen_rel_node *group = &plan->node[11];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 10;
  group->u.group.group_count = 1;
  group->u.group.group_key[0] = aigen_rel_expr_column(plan, 3);
  group->u.group.aggregate_count = 1;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_MIN;
  group->u.group.aggregate[0].expr = aigen_rel_expr_column(plan, 8);
  group->u.group.aggregate[0].name = "mincost";

  define_join(plan, 12, AIGEN_REL_JOIN_INNER, 10, 11);
  join_key(plan, 12, aigen_rel_expr_column(plan, 3),
           aigen_rel_expr_column(plan, 0));
  join_key(plan, 12, aigen_rel_expr_column(plan, 8),
           aigen_rel_expr_column(plan, 1));
  for (uint16_t column = 0; column < 8; ++column)
    join_map(plan, 12, 0, column);

  aigen_rel_node *topn = &plan->node[13];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 12;
  topn->u.topn.key_count = 4;
  topn->u.topn.key_column[0] = 0;
  topn->u.topn.descending[0] = 1;
  topn->u.topn.key_column[1] = 2;
  topn->u.topn.descending[1] = 0;
  topn->u.topn.key_column[2] = 1;
  topn->u.topn.descending[2] = 0;
  topn->u.topn.key_column[3] = 3;
  topn->u.topn.descending[3] = 0;
  topn->u.topn.limit = 100;

  plan->node_count = 14;
  plan->root = 13;
  return aigen_rel_finalize(plan, error, capacity);
}

int aigen_rel_q20_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity) {
  static char paths[5][4096];
  static const char *files[5] = {"nation", "supplier", "part", "partsupp",
                                 "lineitem"};
  memset(plan, 0, sizeof(*plan));
  for (int index = 0; index < 5; ++index)
    if (!raw_path(paths[index], sizeof(paths[index]), raw_dir, files[index])) {
      if (error && capacity)
        snprintf(error, capacity, "q20: raw path too long");
      return 0;
    }

  define_scan(plan, 0, paths[0], "nation", 2, 2);
  scan_column(plan, 0, 0, "n_nationkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 0, 1, "n_name", AIGEN_REL_TYPE_STR, 1);
  define_scan(plan, 1, paths[1], "supplier", 4, 4);
  scan_column(plan, 1, 0, "s_suppkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 1, 1, "s_name", AIGEN_REL_TYPE_STR, 1);
  scan_column(plan, 1, 2, "s_address", AIGEN_REL_TYPE_STR, 2);
  scan_column(plan, 1, 3, "s_nationkey", AIGEN_REL_TYPE_I32, 3);
  define_scan(plan, 2, paths[2], "part", 2, 2);
  scan_column(plan, 2, 0, "p_partkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 2, 1, "p_name", AIGEN_REL_TYPE_STR, 1);
  define_scan(plan, 3, paths[3], "partsupp", 3, 3);
  scan_column(plan, 3, 0, "ps_partkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 3, 1, "ps_suppkey", AIGEN_REL_TYPE_I32, 1);
  scan_column(plan, 3, 2, "ps_availqty", AIGEN_REL_TYPE_I32, 2);
  define_scan(plan, 4, paths[4], "lineitem", 4, 4);
  scan_column(plan, 4, 0, "l_partkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 4, 1, "l_suppkey", AIGEN_REL_TYPE_I32, 1);
  scan_column(plan, 4, 2, "l_shipdate", AIGEN_REL_TYPE_DATE, 2);
  scan_column(plan, 4, 3, "l_quantity", AIGEN_REL_TYPE_DEC2, 3);

  uint32_t n_name = aigen_rel_expr_column(plan, 1);
  uint32_t canada =
      aigen_rel_expr_const_str(plan, "CANADA", (uint32_t)strlen("CANADA"));
  define_filter(plan, 5, 0,
                aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_EQ, n_name, canada));

  define_join(plan, 6, AIGEN_REL_JOIN_INNER, 1, 5);
  join_key(plan, 6, aigen_rel_expr_column(plan, 3),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 6, 0, 1);
  join_map(plan, 6, 0, 2);
  join_map(plan, 6, 0, 0);

  uint32_t p_name = aigen_rel_expr_column(plan, 1);
  uint32_t forest =
      aigen_rel_expr_const_str(plan, "forest", (uint32_t)strlen("forest"));
  define_filter(
      plan, 7, 2,
      aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_STR_STARTS, p_name, forest));

  define_join(plan, 8, AIGEN_REL_JOIN_INNER, 3, 7);
  join_key(plan, 8, aigen_rel_expr_column(plan, 0),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 8, 0, 0);
  join_map(plan, 8, 0, 1);
  join_map(plan, 8, 0, 2);

  define_join(plan, 9, AIGEN_REL_JOIN_INNER, 8, 6);
  join_key(plan, 9, aigen_rel_expr_column(plan, 1),
           aigen_rel_expr_column(plan, 2));
  join_map(plan, 9, 0, 0);
  join_map(plan, 9, 0, 1);
  join_map(plan, 9, 0, 2);

  uint32_t shipdate = aigen_rel_expr_column(plan, 2);
  uint32_t lower =
      aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_GE, shipdate,
                            aigen_rel_expr_const_i64(plan, 8766));
  shipdate = aigen_rel_expr_column(plan, 2);
  uint32_t upper =
      aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_LT, shipdate,
                            aigen_rel_expr_const_i64(plan, 9131));
  define_filter(plan, 10, 4,
                aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_AND, lower, upper));

  define_join(plan, 11, AIGEN_REL_JOIN_INNER, 10, 9);
  join_key(plan, 11, aigen_rel_expr_column(plan, 0),
           aigen_rel_expr_column(plan, 0));
  join_key(plan, 11, aigen_rel_expr_column(plan, 1),
           aigen_rel_expr_column(plan, 1));
  join_map(plan, 11, 0, 0);
  join_map(plan, 11, 0, 1);
  join_map(plan, 11, 1, 2);
  join_map(plan, 11, 0, 3);

  aigen_rel_node *group = &plan->node[12];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 11;
  group->u.group.group_count = 3;
  group->u.group.group_key[0] = aigen_rel_expr_column(plan, 0);
  group->u.group.group_key[1] = aigen_rel_expr_column(plan, 1);
  group->u.group.group_key[2] = aigen_rel_expr_column(plan, 2);
  group->u.group.aggregate_count = 1;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[0].expr = aigen_rel_expr_column(plan, 3);
  group->u.group.aggregate[0].name = "sum_qty";

  uint32_t availqty = aigen_rel_expr_column(plan, 2);
  uint32_t scaled = aigen_rel_expr_binary(
      plan, AIGEN_REL_EXPR_MUL, availqty,
      aigen_rel_expr_const_i64(plan, 200));
  uint32_t sum_qty = aigen_rel_expr_column(plan, 3);
  define_filter(plan, 13, 12,
                aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_GT, scaled,
                                      sum_qty));

  {
    aigen_rel_node *semi = &plan->node[14];
    memset(semi, 0, sizeof(*semi));
    semi->kind = AIGEN_REL_NODE_JOIN;
    semi->u.join.kind = AIGEN_REL_JOIN_SEMI;
    semi->u.join.left = 6;
    semi->u.join.right = 13;
    semi->u.join.key_count = 1;
    semi->u.join.left_key[0] = aigen_rel_expr_column(plan, 2);
    semi->u.join.right_key[0] = aigen_rel_expr_column(plan, 1);
  }

  aigen_rel_node *project = &plan->node[15];
  memset(project, 0, sizeof(*project));
  project->kind = AIGEN_REL_NODE_PROJECT;
  project->u.project.input = 14;
  project->u.project.count = 2;
  project->u.project.expr[0] = aigen_rel_expr_column(plan, 0);
  project->u.project.expr[1] = aigen_rel_expr_column(plan, 1);

  aigen_rel_node *topn = &plan->node[16];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 15;
  topn->u.topn.key_count = 1;
  topn->u.topn.key_column[0] = 0;
  topn->u.topn.descending[0] = 0;
  topn->u.topn.limit = UINT32_MAX;

  plan->node_count = 17;
  plan->root = 16;
  return aigen_rel_finalize(plan, error, capacity);
}

int aigen_rel_q21_plan(aigen_rel_plan *plan, const char *raw_dir, char *error,
                       size_t capacity) {
  static char paths[4][4096];
  static const char *files[4] = {"nation", "supplier", "orders", "lineitem"};
  memset(plan, 0, sizeof(*plan));
  for (int index = 0; index < 4; ++index)
    if (!raw_path(paths[index], sizeof(paths[index]), raw_dir, files[index])) {
      if (error && capacity)
        snprintf(error, capacity, "q21: raw path too long");
      return 0;
    }

  define_scan(plan, 0, paths[0], "nation", 2, 2);
  scan_column(plan, 0, 0, "n_nationkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 0, 1, "n_name", AIGEN_REL_TYPE_STR, 1);
  define_scan(plan, 1, paths[1], "supplier", 3, 3);
  scan_column(plan, 1, 0, "s_suppkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 1, 1, "s_name", AIGEN_REL_TYPE_STR, 1);
  scan_column(plan, 1, 2, "s_nationkey", AIGEN_REL_TYPE_I32, 2);
  define_scan(plan, 2, paths[2], "orders", 2, 2);
  scan_column(plan, 2, 0, "o_orderkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 2, 1, "o_orderstatus", AIGEN_REL_TYPE_STR, 1);
  define_scan(plan, 3, paths[3], "lineitem", 4, 4);
  scan_column(plan, 3, 0, "l_orderkey", AIGEN_REL_TYPE_I32, 0);
  scan_column(plan, 3, 1, "l_suppkey", AIGEN_REL_TYPE_I32, 1);
  scan_column(plan, 3, 2, "l_commitdate", AIGEN_REL_TYPE_DATE, 2);
  scan_column(plan, 3, 3, "l_receiptdate", AIGEN_REL_TYPE_DATE, 3);

  uint32_t n_name = aigen_rel_expr_column(plan, 1);
  uint32_t saudi = aigen_rel_expr_const_str(plan, "SAUDI ARABIA",
                                            (uint32_t)strlen("SAUDI ARABIA"));
  define_filter(plan, 4, 0,
                aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_EQ, n_name, saudi));

  define_join(plan, 5, AIGEN_REL_JOIN_INNER, 1, 4);
  join_key(plan, 5, aigen_rel_expr_column(plan, 2),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 5, 0, 0);
  join_map(plan, 5, 0, 1);

  uint32_t status = aigen_rel_expr_column(plan, 1);
  uint32_t f =
      aigen_rel_expr_const_str(plan, "F", (uint32_t)strlen("F"));
  define_filter(plan, 6, 2,
                aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_EQ, status, f));

  uint32_t receipt = aigen_rel_expr_column(plan, 3);
  uint32_t commit = aigen_rel_expr_column(plan, 2);
  define_filter(plan, 7, 3,
                aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_GT, receipt,
                                      commit));

  aigen_rel_node *late_group = &plan->node[8];
  memset(late_group, 0, sizeof(*late_group));
  late_group->kind = AIGEN_REL_NODE_GROUP;
  late_group->u.group.input = 7;
  late_group->u.group.group_count = 1;
  late_group->u.group.group_key[0] = aigen_rel_expr_column(plan, 0);
  late_group->u.group.aggregate_count = 3;
  late_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  late_group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  late_group->u.group.aggregate[0].name = "late_count";
  late_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_MIN;
  late_group->u.group.aggregate[1].expr = aigen_rel_expr_column(plan, 1);
  late_group->u.group.aggregate[1].name = "min_supp";
  late_group->u.group.aggregate[2].kind = AIGEN_REL_AGG_MAX;
  late_group->u.group.aggregate[2].expr = aigen_rel_expr_column(plan, 1);
  late_group->u.group.aggregate[2].name = "max_supp";

  uint32_t late_min = aigen_rel_expr_column(plan, 2);
  uint32_t late_max = aigen_rel_expr_column(plan, 3);
  define_filter(plan, 9, 8,
                aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_EQ, late_min,
                                      late_max));

  aigen_rel_node *order_group = &plan->node[10];
  memset(order_group, 0, sizeof(*order_group));
  order_group->kind = AIGEN_REL_NODE_GROUP;
  order_group->u.group.input = 3;
  order_group->u.group.group_count = 1;
  order_group->u.group.group_key[0] = aigen_rel_expr_column(plan, 0);
  order_group->u.group.aggregate_count = 2;
  order_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_MIN;
  order_group->u.group.aggregate[0].expr = aigen_rel_expr_column(plan, 1);
  order_group->u.group.aggregate[0].name = "min_supp";
  order_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_MAX;
  order_group->u.group.aggregate[1].expr = aigen_rel_expr_column(plan, 1);
  order_group->u.group.aggregate[1].name = "max_supp";

  uint32_t order_min = aigen_rel_expr_column(plan, 1);
  uint32_t order_max = aigen_rel_expr_column(plan, 2);
  define_filter(plan, 11, 10,
                aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_NE, order_min,
                                      order_max));

  define_join(plan, 12, AIGEN_REL_JOIN_INNER, 9, 11);
  join_key(plan, 12, aigen_rel_expr_column(plan, 0),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 12, 0, 0);
  join_map(plan, 12, 0, 1);
  join_map(plan, 12, 0, 2);

  define_join(plan, 13, AIGEN_REL_JOIN_INNER, 12, 6);
  join_key(plan, 13, aigen_rel_expr_column(plan, 0),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 13, 0, 1);
  join_map(plan, 13, 0, 2);

  define_join(plan, 14, AIGEN_REL_JOIN_INNER, 13, 5);
  join_key(plan, 14, aigen_rel_expr_column(plan, 1),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 14, 0, 1);
  join_map(plan, 14, 1, 1);
  join_map(plan, 14, 0, 0);

  aigen_rel_node *wait_group = &plan->node[15];
  memset(wait_group, 0, sizeof(*wait_group));
  wait_group->kind = AIGEN_REL_NODE_GROUP;
  wait_group->u.group.input = 14;
  wait_group->u.group.group_count = 1;
  wait_group->u.group.group_key[0] = aigen_rel_expr_column(plan, 0);
  wait_group->u.group.aggregate_count = 1;
  wait_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  wait_group->u.group.aggregate[0].expr = aigen_rel_expr_column(plan, 2);
  wait_group->u.group.aggregate[0].name = "numwait";

  define_join(plan, 16, AIGEN_REL_JOIN_INNER, 15, 5);
  join_key(plan, 16, aigen_rel_expr_column(plan, 0),
           aigen_rel_expr_column(plan, 0));
  join_map(plan, 16, 1, 1);
  join_map(plan, 16, 0, 1);

  aigen_rel_node *topn = &plan->node[17];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 16;
  topn->u.topn.key_count = 2;
  topn->u.topn.key_column[0] = 1;
  topn->u.topn.descending[0] = 1;
  topn->u.topn.key_column[1] = 0;
  topn->u.topn.descending[1] = 0;
  topn->u.topn.limit = 100;

  plan->node_count = 18;
  plan->root = 17;
  return aigen_rel_finalize(plan, error, capacity);
}
