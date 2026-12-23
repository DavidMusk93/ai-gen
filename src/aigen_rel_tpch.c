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
