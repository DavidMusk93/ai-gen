#define _POSIX_C_SOURCE 200809L
#include "aigen_rel.h"
#include "aigen_rel_exec.h"
#include "aigen_rel_host.h"
#include "aigen_rel_policy.h"
#include "aigen_rel_raw.h"
#include "aigen_rel_tpch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

static void expect(int condition, const char *message) {
  if (!condition) {
    fprintf(stderr, "FAIL: %s\n", message);
    failures++;
  }
}

static int write_file(const char *path, const char *content) {
  FILE *file = fopen(path, "wb");
  if (!file)
    return 0;
  size_t length = strlen(content);
  int ok = fwrite(content, 1, length, file) == length;
  return fclose(file) == 0 && ok;
}

static void scan_table(aigen_rel_plan *plan, uint32_t node, const char *path,
                       const char *table, uint32_t field_count,
                       uint32_t column_count) {
  aigen_rel_node *spec = &plan->node[node];
  memset(spec, 0, sizeof(*spec));
  spec->kind = AIGEN_REL_NODE_SCAN;
  spec->u.scan.path = path;
  spec->u.scan.table_name = table;
  spec->u.scan.field_count = field_count;
  spec->u.scan.column_count = column_count;
  plan->node_count = node + 1;
  if (plan->node_count > AIGEN_REL_MAX_NODES)
    plan->node_count = AIGEN_REL_MAX_NODES;
}

static void scan_col(aigen_rel_plan *plan, uint32_t node, uint32_t column,
                     const char *name, aigen_rel_type type, uint32_t field) {
  plan->node[node].u.scan.columns[column].name = name;
  plan->node[node].u.scan.columns[column].type = type;
  plan->node[node].u.scan.columns[column].field = field;
}

static void filter_node(aigen_rel_plan *plan, uint32_t node, uint32_t input,
                        uint32_t predicate) {
  aigen_rel_node *spec = &plan->node[node];
  memset(spec, 0, sizeof(*spec));
  spec->kind = AIGEN_REL_NODE_FILTER;
  spec->u.filter.input = input;
  spec->u.filter.predicate = predicate;
  plan->node_count = node + 1;
}

static void join_node(aigen_rel_plan *plan, uint32_t node,
                      aigen_rel_join_kind kind, uint32_t left, uint32_t right,
                      uint32_t left_key, uint32_t right_key) {
  aigen_rel_node *spec = &plan->node[node];
  memset(spec, 0, sizeof(*spec));
  spec->kind = AIGEN_REL_NODE_JOIN;
  spec->u.join.kind = kind;
  spec->u.join.left = left;
  spec->u.join.right = right;
  spec->u.join.key_count = 1;
  spec->u.join.left_key[0] = left_key;
  spec->u.join.right_key[0] = right_key;
  plan->node_count = node + 1;
}

static void join_map(aigen_rel_plan *plan, uint32_t node, uint8_t side,
                     uint16_t column) {
  uint32_t index = plan->node[node].u.join.map_count++;
  plan->node[node].u.join.out_side[index] = side;
  plan->node[node].u.join.out_column[index] = column;
}

static void optimizer_join_base(aigen_rel_plan *plan, const char *left_path,
                                const char *right_path) {
  memset(plan, 0, sizeof(*plan));
  scan_table(plan, 0, left_path, "left", 4, 4);
  scan_col(plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(plan, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(plan, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  scan_table(plan, 1, right_path, "right", 3, 3);
  scan_col(plan, 1, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(plan, 1, 1, "tag", AIGEN_REL_TYPE_STR, 1);
  scan_col(plan, 1, 2, "cost", AIGEN_REL_TYPE_DEC2, 2);
  join_node(plan, 2, AIGEN_REL_JOIN_INNER, 0, 1,
            aigen_rel_expr_column(plan, 0),
            aigen_rel_expr_column(plan, 0));
  join_map(plan, 2, 0, 3);
  join_map(plan, 2, 1, 1);
}

int main(void) {
  char left_path[128], right_path[128], out_path[128];
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_left_%ld.tsv",
           (long)getpid());
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_right_%ld.tsv",
           (long)getpid());
  snprintf(out_path, sizeof out_path, "/tmp/aigen_rel_out_%ld.tsv",
           (long)getpid());
  expect(write_file(left_path,
                    "1\t10\t100\ta\n2\t10\t200\tb\n3\t20\t150\tc\n"
                    "4\t30\t50\td\n"),
         "write left fixture");
  expect(write_file(right_path, "1\tx\t12.50\n1\ty\t13.00\n2\tz\t7.25\n"
                                "9\tw\t1.00\n"),
         "write right fixture");

  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, left_path, "left", 4, 4);
  scan_col(&plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&plan, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  scan_table(&plan, 1, right_path, "right", 3, 3);
  scan_col(&plan, 1, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 1, 1, "tag", AIGEN_REL_TYPE_STR, 1);
  scan_col(&plan, 1, 2, "cost", AIGEN_REL_TYPE_DEC2, 2);

  uint32_t grp = aigen_rel_expr_column(&plan, 1);
  uint32_t ten = aigen_rel_expr_const_i64(&plan, 10);
  uint32_t predicate =
      aigen_rel_expr_binary(&plan, AIGEN_REL_EXPR_GE, grp, ten);
  filter_node(&plan, 2, 0, predicate);

  join_node(&plan, 3, AIGEN_REL_JOIN_INNER, 2, 1,
            aigen_rel_expr_column(&plan, 0),
            aigen_rel_expr_column(&plan, 0));
  join_map(&plan, 3, 0, 0);
  join_map(&plan, 3, 0, 1);
  join_map(&plan, 3, 0, 2);
  join_map(&plan, 3, 0, 3);
  join_map(&plan, 3, 1, 2);

  aigen_rel_node *group = &plan.node[4];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 3;
  group->u.group.group_count = 2;
  group->u.group.group_key[0] = aigen_rel_expr_column(&plan, 1);
  group->u.group.group_key[1] = aigen_rel_expr_column(&plan, 2);
  group->u.group.aggregate_count = 4;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  group->u.group.aggregate[0].name = "count";
  group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[1].expr = aigen_rel_expr_column(&plan, 4);
  group->u.group.aggregate[1].name = "sum";
  group->u.group.aggregate[2].kind = AIGEN_REL_AGG_MIN;
  group->u.group.aggregate[2].expr = aigen_rel_expr_column(&plan, 4);
  group->u.group.aggregate[2].name = "min";
  group->u.group.aggregate[3].kind = AIGEN_REL_AGG_MAX;
  group->u.group.aggregate[3].expr = aigen_rel_expr_column(&plan, 0);
  group->u.group.aggregate[3].name = "max";
  plan.node_count = 5;

  aigen_rel_node *topn = &plan.node[5];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 4;
  topn->u.topn.key_count = 1;
  topn->u.topn.key_column[0] = 3;
  topn->u.topn.descending[0] = 1;
  topn->u.topn.limit = 1;
  plan.node_count = 6;
  plan.root = 5;

  char error[256] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error), "finalize main plan");
  if (error[0])
    fprintf(stderr, "finalize error: %s\n", error);
  aigen_rel_result result;
  expect(aigen_rel_run_reference(&plan, &result, error, sizeof error),
         "reference run main plan");
  if (result.table) {
    expect(result.table->rows == 1, "top-n row count");
    if (result.table->rows == 1) {
      expect(((const int32_t *)result.table->data[0])[0] == 10,
             "group key grp");
      expect(((const int64_t *)result.table->data[1])[0] == 100,
             "group key val");
      expect(((const int64_t *)result.table->data[2])[0] == 2, "count");
      expect(((const int64_t *)result.table->data[3])[0] == 2550, "sum");
      expect(((const int64_t *)result.table->data[4])[0] == 1250, "min");
      expect(((const int32_t *)result.table->data[5])[0] == 1, "max");
    }
  } else {
    expect(0, "reference result missing");
  }
  expect(aigen_rel_write_table(result.table, out_path, error, sizeof error),
         "write result");
  FILE *output = fopen(out_path, "rb");
  char line[128] = "";
  if (output) {
    if (!fgets(line, sizeof line, output))
      line[0] = '\0';
    fclose(output);
  }
  expect(strcmp(line, "10\t100\t2\t2550\t12.50\t1\n") == 0,
         "canonical reference sink row");
  aigen_rel_result_free(&result);

  static aigen_rel_plan semi_plan;
  memset(&semi_plan, 0, sizeof semi_plan);
  scan_table(&semi_plan, 0, left_path, "left", 4, 4);
  scan_col(&semi_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&semi_plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&semi_plan, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&semi_plan, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  scan_table(&semi_plan, 1, right_path, "right", 3, 3);
  scan_col(&semi_plan, 1, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&semi_plan, 1, 1, "tag", AIGEN_REL_TYPE_STR, 1);
  scan_col(&semi_plan, 1, 2, "cost", AIGEN_REL_TYPE_DEC2, 2);
  join_node(&semi_plan, 2, AIGEN_REL_JOIN_SEMI, 0, 1,
            aigen_rel_expr_column(&semi_plan, 0),
            aigen_rel_expr_column(&semi_plan, 0));
  join_node(&semi_plan, 3, AIGEN_REL_JOIN_ANTI, 0, 1,
            aigen_rel_expr_column(&semi_plan, 0),
            aigen_rel_expr_column(&semi_plan, 0));

  aigen_rel_plan semi_only = semi_plan;
  semi_only.node_count = 3;
  semi_only.root = 2;
  expect(aigen_rel_finalize(&semi_only, error, sizeof error),
         "finalize semi plan");
  expect(aigen_rel_run_reference(&semi_only, &result, error, sizeof error),
         "reference semi run");
  if (result.table) {
    expect(result.table->rows == 2, "semi row count");
    if (result.table->rows == 2) {
      const int32_t *ids = result.table->data[0];
      expect(ids[0] == 1 && ids[1] == 2, "semi ids once in left order");
    }
  }
  aigen_rel_result_free(&result);

  aigen_rel_plan anti_only = semi_plan;
  anti_only.node_count = 4;
  anti_only.root = 3;
  expect(aigen_rel_finalize(&anti_only, error, sizeof error),
         "finalize anti plan");
  expect(aigen_rel_run_reference(&anti_only, &result, error, sizeof error),
         "reference anti run");
  if (result.table) {
    expect(result.table->rows == 2, "anti row count");
    if (result.table->rows == 2) {
      const int32_t *ids = result.table->data[0];
      expect(ids[0] == 3 && ids[1] == 4, "anti ids in left order");
    }
  }
  aigen_rel_result_free(&result);

  /* Project: reorder columns, keep exact slices and evaluate an expression. */
  static aigen_rel_plan project_plan;
  memset(&project_plan, 0, sizeof project_plan);
  scan_table(&project_plan, 0, left_path, "left", 4, 4);
  scan_col(&project_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&project_plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&project_plan, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&project_plan, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  aigen_rel_node *project = &project_plan.node[1];
  memset(project, 0, sizeof(*project));
  project->kind = AIGEN_REL_NODE_PROJECT;
  project->u.project.input = 0;
  project->u.project.count = 3;
  project->u.project.expr[0] = aigen_rel_expr_column(&project_plan, 3);
  project->u.project.expr[1] = aigen_rel_expr_column(&project_plan, 0);
  project->u.project.expr[2] = aigen_rel_expr_binary(
      &project_plan, AIGEN_REL_EXPR_ADD, aigen_rel_expr_column(&project_plan, 2),
      aigen_rel_expr_column(&project_plan, 0));
  project_plan.node_count = 2;
  project_plan.root = 1;
  expect(aigen_rel_finalize(&project_plan, error, sizeof error),
         "finalize project plan");
  expect(aigen_rel_run_reference(&project_plan, &result, error, sizeof error),
         "reference project run");
  if (result.table) {
    expect(result.table->rows == 4, "project row count");
    expect(result.table->column_count == 3, "project column count");
    if (result.table->rows == 4) {
      const aigen_raw_slice *slices = result.table->data[0];
      expect(result.table->base[0] &&
                 memcmp(result.table->base[0] + slices[0].offset, "a", 1) == 0,
             "project keeps string slices");
      const int32_t *ids = result.table->data[1];
      const int64_t *sums = result.table->data[2];
      expect(ids[0] == 1 && sums[0] == 101 && ids[3] == 4 &&
                 sums[3] == 54,
             "project reorders and evaluates expressions");
    }
  }
  aigen_rel_result_free(&result);

  char feature_path[128];
  snprintf(feature_path, sizeof feature_path, "/tmp/aigen_rel_feature_%ld.tsv",
           (long)getpid());
  write_file(feature_path,
             "1\tPROMO-A\t1995-06-01\t100.00\n"
             "2\tOTHER\t1996-01-01\t50.00\n"
             "3\tPROMO-B\t1995-12-31\t25.00\n");
  static aigen_rel_plan feature_plan;
  memset(&feature_plan, 0, sizeof feature_plan);
  scan_table(&feature_plan, 0, feature_path, "left", 4, 4);
  scan_col(&feature_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&feature_plan, 0, 1, "tag", AIGEN_REL_TYPE_STR, 1);
  scan_col(&feature_plan, 0, 2, "day", AIGEN_REL_TYPE_DATE, 2);
  scan_col(&feature_plan, 0, 3, "amount", AIGEN_REL_TYPE_DEC2, 3);
  uint32_t like = aigen_rel_expr_binary(
      &feature_plan, AIGEN_REL_EXPR_STR_LIKE,
      aigen_rel_expr_column(&feature_plan, 1),
      aigen_rel_expr_const_str(&feature_plan, "PROMO%", 6));
  uint32_t year_eq = aigen_rel_expr_binary(
      &feature_plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_unary(&feature_plan, AIGEN_REL_EXPR_DATE_YEAR,
                           aigen_rel_expr_column(&feature_plan, 2)),
      aigen_rel_expr_const_i64(&feature_plan, 1995));
  filter_node(&feature_plan, 1, 0,
              aigen_rel_expr_binary(&feature_plan, AIGEN_REL_EXPR_AND, like,
                                    year_eq));
  aigen_rel_node *feature_project = &feature_plan.node[2];
  memset(feature_project, 0, sizeof(*feature_project));
  feature_project->kind = AIGEN_REL_NODE_PROJECT;
  feature_project->u.project.input = 1;
  feature_project->u.project.count = 3;
  feature_project->u.project.expr[0] = aigen_rel_expr_substr(
      &feature_plan, aigen_rel_expr_column(&feature_plan, 1), 0, 2);
  feature_project->u.project.expr[1] = aigen_rel_expr_unary(
      &feature_plan, AIGEN_REL_EXPR_DATE_YEAR,
      aigen_rel_expr_column(&feature_plan, 2));
  feature_project->u.project.expr[2] = aigen_rel_expr_column(&feature_plan, 0);
  feature_plan.node_count = 3;
  feature_plan.root = 2;
  expect(aigen_rel_finalize(&feature_plan, error, sizeof error),
         "finalize feature plan");
  expect(aigen_rel_run_reference(&feature_plan, &result, error, sizeof error),
         "reference feature run");
  if (result.table) {
    expect(result.table->rows == 2 && result.table->column_count == 3,
           "feature row/column count");
    if (result.table->rows == 2) {
      const aigen_raw_slice *slices = result.table->data[0];
      const int64_t *years = result.table->data[1];
      const int32_t *ids = result.table->data[2];
      expect(result.table->base[0] &&
                 slices[0].length == 2 && slices[1].length == 2 &&
                 memcmp(result.table->base[0] + slices[0].offset, "PR", 2) ==
                     0 &&
                 memcmp(result.table->base[0] + slices[1].offset, "PR", 2) ==
                     0,
             "substring project slices");
      expect(years[0] == 1995 && years[1] == 1995 && ids[0] == 1 &&
                 ids[1] == 3,
             "like/date-year filter values");
    }
  }
  aigen_rel_result_free(&result);

  static aigen_rel_plan left_join_plan;
  memset(&left_join_plan, 0, sizeof left_join_plan);
  scan_table(&left_join_plan, 0, left_path, "left", 4, 1);
  scan_col(&left_join_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_table(&left_join_plan, 1, right_path, "right", 3, 2);
  scan_col(&left_join_plan, 1, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&left_join_plan, 1, 1, "cost", AIGEN_REL_TYPE_DEC2, 2);
  join_node(&left_join_plan, 2, AIGEN_REL_JOIN_LEFT, 0, 1,
            aigen_rel_expr_column(&left_join_plan, 0),
            aigen_rel_expr_column(&left_join_plan, 0));
  join_map(&left_join_plan, 2, 0, 0);
  join_map(&left_join_plan, 2, 1, 1);
  left_join_plan.node_count = 3;
  left_join_plan.root = 2;
  expect(aigen_rel_finalize(&left_join_plan, error, sizeof error),
         "finalize left join plan");
  expect(aigen_rel_run_reference(&left_join_plan, &result, error,
                                 sizeof error),
         "reference left join run");
  if (result.table) {
    expect(result.table->rows == 5, "left join row count");
    if (result.table->rows == 5) {
      const int32_t *ids = result.table->data[0];
      const int64_t *costs = result.table->data[1];
      expect(ids[0] == 1 && ids[1] == 1 && ids[2] == 2 && ids[3] == 3 &&
                 ids[4] == 4,
             "left join left order");
      expect(costs[0] + costs[1] == 2550 && costs[2] == 725 &&
                 costs[3] == 0 && costs[4] == 0,
             "left join unmatched zero cells");
    }
  }
  aigen_rel_result_free(&result);
  unlink(feature_path);

  /* Validation rejections. */
  static aigen_rel_plan bad;
  memset(&bad, 0, sizeof bad);
  scan_table(&bad, 0, left_path, "left", 4, 2);
  scan_col(&bad, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&bad, 0, 1, "dup", AIGEN_REL_TYPE_I32, 0);
  bad.root = 0;
  expect(!aigen_rel_finalize(&bad, error, sizeof error),
         "reject duplicate field mapping");

  memset(&bad, 0, sizeof bad);
  scan_table(&bad, 0, left_path, "left", 4, 4);
  scan_col(&bad, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&bad, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&bad, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&bad, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  uint32_t name = aigen_rel_expr_column(&bad, 3);
  uint32_t twelve = aigen_rel_expr_const_i64(&bad, 12);
  uint32_t bad_pred =
      aigen_rel_expr_binary(&bad, AIGEN_REL_EXPR_EQ, name, twelve);
  filter_node(&bad, 1, 0, bad_pred);
  bad.root = 1;
  expect(!aigen_rel_finalize(&bad, error, sizeof error),
         "reject string/integer comparison");

  memset(&bad, 0, sizeof bad);
  scan_table(&bad, 0, left_path, "left", 4, 4);
  scan_col(&bad, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&bad, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&bad, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&bad, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  aigen_rel_node *bad_group = &bad.node[1];
  memset(bad_group, 0, sizeof(*bad_group));
  bad_group->kind = AIGEN_REL_NODE_GROUP;
  bad_group->u.group.input = 0;
  bad_group->u.group.group_count = 1;
  bad_group->u.group.group_key[0] =
      aigen_rel_expr_const_str(&bad, "x", 1);
  bad_group->u.group.aggregate_count = 1;
  bad_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  bad_group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  bad.node_count = 2;
  bad.root = 1;
  expect(!aigen_rel_finalize(&bad, error, sizeof error),
         "reject non-column string group key");

  static aigen_rel_plan string_group;
  memset(&string_group, 0, sizeof string_group);
  scan_table(&string_group, 0, left_path, "left", 4, 4);
  scan_col(&string_group, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&string_group, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&string_group, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&string_group, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  aigen_rel_node *string_group_node = &string_group.node[1];
  memset(string_group_node, 0, sizeof(*string_group_node));
  string_group_node->kind = AIGEN_REL_NODE_GROUP;
  string_group_node->u.group.input = 0;
  string_group_node->u.group.group_count = 1;
  string_group_node->u.group.group_key[0] =
      aigen_rel_expr_column(&string_group, 3);
  string_group_node->u.group.aggregate_count = 2;
  string_group_node->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  string_group_node->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  string_group_node->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  string_group_node->u.group.aggregate[1].expr =
      aigen_rel_expr_column(&string_group, 2);
  string_group_node->u.group.aggregate[1].result_type = AIGEN_REL_TYPE_DEC4;
  string_group.node_count = 2;
  string_group.root = 1;
  expect(aigen_rel_finalize(&string_group, error, sizeof error),
         "finalize string group plan");
  expect(aigen_rel_run_reference(&string_group, &result, error,
                                 sizeof error),
         "reference string group run");
  if (result.table) {
    expect(result.table->rows == 4, "string group row count");
    expect(result.table->types[2] == AIGEN_REL_TYPE_DEC4,
           "string group decimal result type");
    if (result.table->rows == 4) {
      const aigen_raw_slice *slices = result.table->data[0];
      expect(result.table->base[0] &&
                 slices[0].length == 1 &&
                 result.table->base[0][slices[0].offset] == 'a',
             "string group key slice");
      expect(((const int64_t *)result.table->data[2])[0] == 100,
             "string group sum atoms");
    }
  }
  aigen_rel_result_free(&result);

  static const struct {
    const char *text;
    const char *pattern;
    int expected;
  } like_cases[] = {
      {"", "", 1},
      {"a", "", 0},
      {"", "%", 1},
      {"abc", "abc", 1},
      {"abcd", "abc", 0},
      {"xxspecialxxrequestsyy", "%special%requests%", 1},
      {"xxspecialxxrequest", "%special%requests%", 0},
      {"abc", "abc%", 1},
      {"xabc", "abc%", 0},
      {"abc", "%abc", 1},
      {"xabcx", "%abc", 0},
      {"xabc", "x%c", 1},
      {"xab", "x%c", 0},
      {"ab", "%a%b%", 1},
      {"a", "%a%b%", 0},
      {"abc", "%ab%bc%", 0},
      {"abcab", "%ab%ab%", 1},
      {"a_b", "a_b", 1},
      {"axb", "a_b", 1},
      {"aXb", "a_b", 1},
      {"ab", "a_b", 0},
      {"a%b", "a%b", 1},
      {"aXb", "a%b", 1},
      {"aaaaaaaaa", "%a%a%a%a%a%a%a%a%a%", 1},
      {"aaaaaaaa", "%a%a%a%a%a%a%a%a%a%", 0},
      {"xxxxxxxxxxxxxxxxxxxxspecial", "%special%", 1},
      {"xxxxxxxxxxxxxxxxxxxxxxxxxxx", "%special%", 0},
      {"0123456789abcdefghijklmnopqrstuvwxyz_tail", "%_tail", 1},
      {"0123456789abcdefghijklmnopqrstuvwxyz_taco", "%_tail", 0},
      {"xxxxxxxxxxxxxxxxxxxxabXabcz", "%abcz", 1},
  };
  {
    const char *row = "xxspecialxxrequestsyy";
    size_t row_len = strlen(row);
    uint64_t row_count = 8192;
    char *base = (char *)malloc(row_count * row_len);
    aigen_raw_slice *slices =
        (aigen_raw_slice *)malloc((size_t)row_count * sizeof(*slices));
    uint64_t *out = (uint64_t *)malloc((size_t)row_count * sizeof(*out));
    const char *pattern = "%special%requests%";
    aigen_rel_like_program prog;
    aigen_rel_like_compile_pattern(pattern, (uint32_t)strlen(pattern), &prog);
    expect(base != NULL && slices != NULL && out != NULL,
           "allocate like buffer route fixture");
    if (base && slices && out) {
      for (uint64_t row_index = 0; row_index < row_count; ++row_index) {
        memcpy(base + row_index * row_len, row, row_len);
        slices[row_index] =
            aigen_raw_slice_make(row_index * row_len, (uint32_t)row_len);
      }
      uint64_t got = aigen_rel_filter_like_rows(
          base, slices, row_count, NULL, pattern,
          (uint32_t)strlen(pattern), &prog, 0, out);
      expect(got == row_count && out[0] == 0 &&
                 out[row_count - 1] == row_count - 1,
             "like buffer route sampling matches all rows");
    }
    free(base);
    free(slices);
    free(out);
  }
  {
    uint64_t mixed_rows = 8193;
    size_t stride = 32;
    char *base = (char *)malloc((size_t)mixed_rows * stride);
    aigen_raw_slice *slices =
        (aigen_raw_slice *)malloc((size_t)mixed_rows * sizeof(*slices));
    uint64_t *out = (uint64_t *)malloc((size_t)mixed_rows * sizeof(*out));
    const char *pattern = "%special%requests%";
    aigen_rel_like_program prog;
    aigen_rel_like_compile_pattern(pattern, (uint32_t)strlen(pattern), &prog);
    expect(base != NULL && slices != NULL && out != NULL,
           "allocate mixed like buffer fixture");
    if (base && slices && out) {
      const char *hit = "xxspecialxxrequestsyy";
      const char *miss = "xxxxxxxxxxxxxxxxxxxxxxxx";
      for (uint64_t row_index = 0; row_index < mixed_rows; ++row_index) {
        const char *source =
            (row_index < 64u || row_index % 7u == 0 ||
             row_index + 1u == mixed_rows)
                ? hit
                : miss;
        memcpy(base + row_index * stride, source, strlen(source));
        slices[row_index] = aigen_raw_slice_make(
            (uint64_t)(row_index * stride), (uint32_t)strlen(source));
      }
      uint64_t positive = aigen_rel_filter_like_rows(
          base, slices, mixed_rows, NULL, pattern,
          (uint32_t)strlen(pattern), &prog, 0, out);
      uint64_t expect_positive = 0;
      int positive_ok = 1;
      for (uint64_t row_index = 0; row_index < mixed_rows; ++row_index)
        if (row_index < 64u || row_index % 7u == 0 ||
            row_index + 1u == mixed_rows) {
          if (expect_positive >= positive || out[expect_positive] != row_index)
            positive_ok = 0;
          expect_positive++;
        }
      expect(positive == expect_positive && positive_ok,
             "like buffer route sparse mixed matches");
      uint64_t negated = aigen_rel_filter_like_rows(
          base, slices, mixed_rows, NULL, pattern,
          (uint32_t)strlen(pattern), &prog, 1, out);
      uint64_t expect_negated = 0;
      int negated_ok = 1;
      for (uint64_t row_index = 0; row_index < mixed_rows; ++row_index)
        if (!(row_index < 64u || row_index % 7u == 0 ||
              row_index + 1u == mixed_rows)) {
          if (expect_negated >= negated ||
              out[expect_negated] != row_index)
            negated_ok = 0;
          expect_negated++;
        }
      expect(negated == expect_negated && negated_ok,
             "like buffer route negated mixed matches");
    }
    free(base);
    free(slices);
    free(out);
  }
  for (size_t i = 0; i < sizeof(like_cases) / sizeof(like_cases[0]); ++i) {
    uint32_t text_length = (uint32_t)strlen(like_cases[i].text);
    uint32_t pattern_length = (uint32_t)strlen(like_cases[i].pattern);
    int reference = (int)aigen_rel_like_bytes(
                        like_cases[i].text, text_length, like_cases[i].pattern,
                        pattern_length) != 0;
    aigen_rel_like_program program;
    aigen_rel_like_compile_pattern(like_cases[i].pattern, pattern_length,
                                   &program);
    int compiled = (int)aigen_rel_like_program_bytes(
                       like_cases[i].text, text_length, like_cases[i].pattern,
                       pattern_length, &program) != 0;
    expect(reference == like_cases[i].expected, "like reference semantics");
    expect(compiled == like_cases[i].expected, "like compiled semantics");
  }

  expect(aigen_rel_policy_group_mode(1) == AIGEN_REL_GROUP_MODE_SORTED,
         "policy sorted group mode");
  expect(aigen_rel_policy_group_mode(0) == AIGEN_REL_GROUP_MODE_HASH,
         "policy hash group mode");
  expect(aigen_rel_policy_group_buckets(1000) == 2048,
         "policy group bucket sizing");
  expect(aigen_rel_policy_group_domain_buckets(12000000, 400000) == 1048576,
         "policy group domain sizing bounds dense key range");
  expect(aigen_rel_policy_group_domain_buckets(1000, 10) == 16,
         "policy group domain sizing tiny range");
  expect(aigen_rel_policy_group_domain_buckets(12000000, 0) ==
             aigen_rel_policy_group_buckets(12000000),
         "policy group domain ignores empty range");
  expect(aigen_rel_policy_group_domain_buckets(12000000, 12000000) ==
             aigen_rel_policy_group_buckets(12000000),
         "policy group domain keeps standard range at row bound");
  expect(aigen_rel_policy_group_domain_admit(12000000, 400000),
         "policy group direct domain admits dense key range");
  expect(aigen_rel_policy_group_domain_admit(1024, 1024),
         "policy group direct domain admits span equal to rows");
  expect(!aigen_rel_policy_group_domain_admit(1023, 10),
         "policy group direct domain declines small inputs");
  expect(!aigen_rel_policy_group_domain_admit(12000000, 12000001),
         "policy group direct domain declines sparse spans");
  expect(!aigen_rel_policy_group_domain_admit(12000000, 0),
         "policy group direct domain declines empty spans");
  expect(!aigen_rel_policy_group_domain_admit(12000000, (4u << 20) + 1u),
         "policy group direct domain caps slot span");
  expect(aigen_rel_policy_join_buckets(1000, 100000) == 2048,
         "policy probe-heavy join buckets");
  expect(aigen_rel_policy_join_buckets(100000, 1000) == 131072,
         "policy build-heavy join buckets");
  expect(aigen_rel_policy_join_buckets(100000, 150000) == 131072,
         "policy mild probe bias join buckets");
  expect(aigen_rel_policy_topn_mode(100, 10, 1) == AIGEN_REL_TOPN_MODE_HEAP,
         "policy bounded topn heap mode");
  expect(aigen_rel_policy_topn_mode(10, 10, 1) == AIGEN_REL_TOPN_MODE_FULL,
         "policy full topn mode");
  expect(aigen_rel_policy_topn_mode(100000, UINT32_MAX, 1) ==
             AIGEN_REL_TOPN_MODE_FULL,
         "policy unlimited topn full mode");
  expect(aigen_rel_policy_scan_filter_fuse(2048, 1024),
         "policy scan/filter fused at half pass");
  expect(!aigen_rel_policy_scan_filter_fuse(2048, 1025),
         "policy scan/filter declined above half pass");
  expect(!aigen_rel_policy_scan_filter_fuse(63, 0),
         "policy scan/filter declined tiny sample");
  expect(aigen_rel_policy_scan_filter_fuse(64, 0),
         "policy scan/filter fused selective sample");
  expect(aigen_rel_policy_scan_operator_fuse(2048),
         "policy scan/operator fused row bound");
  expect(!aigen_rel_policy_scan_operator_fuse(2047),
         "policy scan/operator declined below row bound");
  expect(!aigen_rel_policy_scan_operator_admit(2, 2048, 2048, 12000000, 24),
         "policy scan/operator declined narrow scan");
  expect(aigen_rel_policy_scan_operator_admit(4, 2048, 2048, 12000000, 24),
         "policy scan/operator admits high-pass wide scan");
  expect(!aigen_rel_policy_scan_operator_admit(4, 2048, 100, 300000, 24),
         "policy scan/operator declined small dense output");
  expect(aigen_rel_policy_scan_operator_admit(4, 2048, 100, 600000, 24),
         "policy scan/operator admits large dense output");
  expect(!aigen_rel_policy_scan_lazy_admit(0, 4, 2048, 100),
         "policy scan/lazy declined without deferred columns");
  expect(!aigen_rel_policy_scan_lazy_admit(2, 4, 63, 0),
         "policy scan/lazy declined tiny sample");
  expect(!aigen_rel_policy_scan_lazy_admit(5, 4, 2048, 100),
         "policy scan/lazy rejects impossible column counts");
  expect(aigen_rel_policy_scan_lazy_admit(2, 4, 64, 32),
         "policy scan/lazy admits selective sample");
  expect(!aigen_rel_policy_scan_lazy_admit(3, 4, 2048, 1200),
         "policy scan/lazy declines high-pass sample");
  expect(!aigen_rel_policy_scan_lazy_admit(2, 4, 2048, 4096),
         "policy scan/lazy rejects impossible sampled counts");
  expect(aigen_rel_policy_scan_lazy_compact_admit(2, 4, 2048, 256),
         "policy scan/lazy-compact admits low-pass sample");
  expect(aigen_rel_policy_scan_lazy_compact_admit(2, 4, 2048, 257),
         "policy scan/lazy-compact admits moderate-pass sample");
  expect(!aigen_rel_policy_scan_lazy_compact_admit(2, 4, 2048, 1200),
         "policy scan/lazy-compact declines high-pass sample");
  expect(!aigen_rel_policy_scan_lazy_compact_admit(0, 4, 2048, 10),
         "policy scan/lazy-compact declines without deferred columns");
  expect(aigen_rel_policy_join_host_probe_admit(256, 85),
         "policy join/host-probe admits sparse matches");
  expect(!aigen_rel_policy_join_host_probe_admit(256, 86),
         "policy join/host-probe declines dense matches");
  expect(!aigen_rel_policy_join_host_probe_admit(0, 0),
         "policy join/host-probe declines empty sample");
  expect(aigen_rel_policy_join_prefilter_admit(64, 131072),
         "policy join/prefilter admits minimum skew boundary");
  expect(!aigen_rel_policy_join_prefilter_admit(63, 131072),
         "policy join/prefilter declines tiny probe");
  expect(!aigen_rel_policy_join_prefilter_admit(64, 131071),
         "policy join/prefilter declines small build");
  expect(aigen_rel_policy_join_prefilter_admit(65536, 131072),
         "policy join/prefilter admits 2x skew boundary");
  expect(!aigen_rel_policy_join_prefilter_admit(65537, 131072),
         "policy join/prefilter declines shallow skew");
  expect(!aigen_rel_policy_join_prefilter_admit(0, 0),
         "policy join/prefilter declines empty inputs");
  expect(aigen_rel_policy_scan_filter_admit(0, 4, 2048, 1024),
         "policy scan/filter admits selective sample");
  expect(!aigen_rel_policy_scan_filter_admit(1, 3, 2048, 1290),
         "policy scan/filter declines high-pass sample");
  expect(!aigen_rel_policy_scan_raw_admit(0, 3, 2048, 100),
         "policy scan/raw declines unsupported predicate");
  expect(!aigen_rel_policy_scan_raw_admit(1, 1, 2048, 100),
         "policy scan/raw declines single predicate column");
  expect(!aigen_rel_policy_scan_raw_admit(1, 3, 63, 0),
         "policy scan/raw declines tiny sample");
  expect(aigen_rel_policy_scan_raw_admit(1, 3, 2048, 1024),
         "policy scan/raw admits selective sample");
  expect(!aigen_rel_policy_scan_raw_admit(1, 3, 2048, 1025),
         "policy scan/raw declines high-pass sample");
  expect(aigen_rel_policy_scan_fanout_admit(2, 2048),
         "policy scan/fanout admits two branches at row bound");
  expect(!aigen_rel_policy_scan_fanout_admit(1, 2048),
         "policy scan/fanout declined single branch");
  expect(!aigen_rel_policy_scan_fanout_admit(2, 2047),
         "policy scan/fanout declined below row bound");
  expect(aigen_rel_policy_join_stream_order(12000000, 3000000),
         "policy join stream prefers larger streamed side");
  expect(!aigen_rel_policy_join_stream_order(3000000, 12000000),
         "policy join stream keeps smaller streamed side");
  expect(!aigen_rel_policy_join_stream_order(1000, 1000),
         "policy join stream keeps tie order");
  expect(aigen_rel_policy_join_domain_admit(1599200, 59269, 400000),
         "policy join domain admits build-dominant dense keys");
  expect(aigen_rel_policy_join_domain_admit(UINT64_MAX / 2u, 1024, 400000),
         "policy join domain admits huge build-dominant dense keys");
  expect(!aigen_rel_policy_join_domain_admit(455620, 11997996, 400000),
         "policy join domain declines probe-heavy large build");
  expect(aigen_rel_policy_join_domain_admit(20000, 3000000, 400000),
         "policy join domain admits sparse probe-heavy build");
  expect(!aigen_rel_policy_join_domain_admit(4095, 100000, 4000),
         "policy join domain declines probe-heavy tiny build");
  expect(!aigen_rel_policy_join_domain_admit(65536, 3000000, 400000),
         "policy join domain declines probe-heavy 16-bit overflow build");
  expect(!aigen_rel_policy_join_domain_admit(20000, 79999, 4000),
         "policy join domain declines mild probe bias");
  expect(!aigen_rel_policy_join_domain_admit(20000, 3000000, 1048577),
         "policy join domain declines probe-heavy oversized span");
  expect(!aigen_rel_policy_join_domain_admit(1023, 1024, 1024),
         "policy join domain declines below build row minimum");
  expect(!aigen_rel_policy_join_domain_admit(6000000, 1000000, 4194305),
         "policy join domain declines oversized span");
  expect(aigen_rel_policy_join_runtime_filter_admit(4096, 1000000, 200000),
         "policy runtime join filter admits selective bounded build");
  expect(aigen_rel_policy_join_runtime_filter_admit(4096, 65536, 1u << 24),
         "policy runtime join filter admits 16x skew boundary and span");
  expect(!aigen_rel_policy_join_runtime_filter_admit(4096, 32768, 1024),
         "policy runtime join filter declines 8x skew");
  expect(!aigen_rel_policy_join_runtime_filter_admit(31, 1000000, 1024),
         "policy runtime join filter declines tiny build");
  expect(aigen_rel_policy_join_runtime_filter_admit(32, 512, 64),
         "policy runtime join filter admits 32-row minimum build");
  expect(aigen_rel_policy_join_runtime_filter_admit(57, 1500000, 6000000),
         "policy runtime join filter admits q18 tiny selective build");
  expect(!aigen_rel_policy_join_runtime_filter_admit(4096, 16000, 1024),
         "policy runtime join filter declines low probe skew");
  expect(!aigen_rel_policy_join_runtime_filter_admit(1500000, 6000000, 6000000),
         "policy runtime join filter declines dense quarter-build q7 shape");
  expect(!aigen_rel_policy_join_runtime_filter_admit(1024, 1023, 1024),
         "policy runtime join filter declines tiny probe");
  expect(!aigen_rel_policy_join_runtime_filter_admit(4096, 1000000,
                                                     (1u << 24) + 1),
         "policy runtime join filter declines oversized span");

  char raw_path[128];
  snprintf(raw_path, sizeof raw_path, "/tmp/aigen_rel_raw_%ld.tsv",
           (long)getpid());
  expect(write_file(raw_path,
                    "1994-01-01\t10.00\t100.00\tALPHA\t1\n"
                    "1994-06-15\t24.00\t200.00\tBETA\t2\n"
                    "1995-01-01\t5.00\t300.00\tGAMMA\t3\n"
                    "1994-02-31\t1.00\t400.00\tDELTA\t4\n"
                    "bad-date\t2.00\t500.00\tEPSILON\t5\n"),
         "write raw predicate fixture");
  expect(aigen_raw_parse_scalar(AIGEN_RAW_DEC2, "12.34", 5, &(int64_t){0}),
         "parse scalar dec2");
  expect(aigen_raw_parse_scalar(AIGEN_RAW_DATE, "1994-01-01", 10,
                                &(int64_t){0}),
         "parse scalar date");
  expect(!aigen_raw_parse_scalar(AIGEN_RAW_DEC2, "bad", 3, &(int64_t){0}),
         "parse scalar rejects bad dec2");
  static aigen_rel_plan raw_plan;
  memset(&raw_plan, 0, sizeof raw_plan);
  scan_table(&raw_plan, 0, raw_path, "raw", 5, 5);
  scan_col(&raw_plan, 0, 0, "day", AIGEN_REL_TYPE_DATE, 0);
  scan_col(&raw_plan, 0, 1, "qty", AIGEN_REL_TYPE_DEC2, 1);
  scan_col(&raw_plan, 0, 2, "price", AIGEN_REL_TYPE_DEC2, 2);
  scan_col(&raw_plan, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  scan_col(&raw_plan, 0, 4, "id", AIGEN_REL_TYPE_I32, 4);
  raw_plan.root = 0;
  expect(aigen_rel_finalize(&raw_plan, error, sizeof error),
         "finalize raw predicate plan");
  uint32_t date_lo = aigen_rel_expr_binary(
      &raw_plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&raw_plan, 0),
      aigen_rel_expr_const_i64(&raw_plan, 8766));
  uint32_t date_hi = aigen_rel_expr_binary(
      &raw_plan, AIGEN_REL_EXPR_LT, aigen_rel_expr_column(&raw_plan, 0),
      aigen_rel_expr_const_i64(&raw_plan, 9131));
  uint32_t qty_hi = aigen_rel_expr_binary(
      &raw_plan, AIGEN_REL_EXPR_LT, aigen_rel_expr_column(&raw_plan, 1),
      aigen_rel_expr_const_i64(&raw_plan, 2400));
  uint32_t raw_pred = aigen_rel_expr_binary(
      &raw_plan, AIGEN_REL_EXPR_AND,
      aigen_rel_expr_binary(&raw_plan, AIGEN_REL_EXPR_AND, date_lo, date_hi),
      qty_hi);
  aigen_rel_raw_program raw_program;
  expect(aigen_rel_raw_compile(&raw_plan, &raw_plan.node[0], raw_pred,
                               &raw_program),
         "compile raw predicate");
  expect(raw_program.flat_all && raw_program.flat_count == 3,
         "compile flattens conjunction");
  expect(raw_program.fast_filter_supported &&
             raw_program.fast_filter.leaf_count == 3,
         "compile builds flat fast filter");
  static const aigen_raw_column raw_columns[] = {
      {"day", AIGEN_RAW_DATE, 0},
      {"qty", AIGEN_RAW_DEC2, 1},
      {"price", AIGEN_RAW_DEC2, 2},
      {"name", AIGEN_RAW_STR, 3},
      {"id", AIGEN_RAW_I32, 4},
  };
  aigen_raw_tile_reader *raw_reader = NULL;
  expect(aigen_raw_tile_open(raw_path, raw_columns, 5, 5, 8, &raw_reader,
                             error, sizeof error),
         "open raw predicate tile");
  if (raw_reader != NULL) {
    expect(aigen_raw_tile_set_lazy(raw_reader, 0x1fu, error, sizeof error),
           "raw predicate lazy slices");
    aigen_raw_tile raw_tile;
    expect(aigen_raw_tile_next(raw_reader, &raw_tile, error, sizeof error) ==
               1,
           "read raw predicate tile");
    uint64_t selected[8];
    uint64_t selected_count = 0;
    uint64_t unknown_count = 0;
    expect(aigen_rel_raw_select(&raw_program, &raw_plan.node[0], &raw_tile,
                                NULL, 0, selected, &selected_count,
                                &unknown_count),
           "select raw predicate rows");
    expect(selected_count == 3 && selected[0] == 0 && selected[1] == 3 &&
               selected[2] == 4 && unknown_count == 1,
           "raw predicate keeps matches and unknown rows");
    uint32_t like = aigen_rel_expr_binary(
        &raw_plan, AIGEN_REL_EXPR_STR_LIKE,
        aigen_rel_expr_column(&raw_plan, 3),
        aigen_rel_expr_const_str(&raw_plan, "%TA%", 4));
    uint32_t not_like =
        aigen_rel_expr_unary(&raw_plan, AIGEN_REL_EXPR_NOT, like);
    uint32_t id_one = aigen_rel_expr_binary(
        &raw_plan, AIGEN_REL_EXPR_EQ, aigen_rel_expr_column(&raw_plan, 4),
        aigen_rel_expr_const_i64(&raw_plan, 1));
    uint32_t string_pred = aigen_rel_expr_binary(
        &raw_plan, AIGEN_REL_EXPR_OR, not_like, id_one);
    aigen_rel_raw_program string_program;
    expect(aigen_rel_raw_compile(&raw_plan, &raw_plan.node[0], string_pred,
                                 &string_program),
           "compile raw string predicate");
    expect(!string_program.fast_filter_supported,
           "string predicate declines numeric fast filter");
    expect(aigen_rel_raw_select(&string_program, &raw_plan.node[0],
                                &raw_tile, NULL, 0, selected,
                                &selected_count, &unknown_count),
           "select raw string rows");
    expect(selected_count == 3 && selected[0] == 0 && selected[1] == 2 &&
               selected[2] == 4 && unknown_count == 0,
           "raw string predicate matches");
  }
  aigen_raw_tile_close(raw_reader);

  char heap_path[128];
  snprintf(heap_path, sizeof heap_path, "/tmp/aigen_rel_topn_heap_%ld.tsv",
           (long)getpid());
  write_file(heap_path,
             "5\t1\n1\t2\n5\t3\n2\t4\n5\t5\n3\t6\n2\t7\n4\t8\n"
             "1\t9\n3\t10\n");
  static aigen_rel_plan heap_plan;
  memset(&heap_plan, 0, sizeof heap_plan);
  scan_table(&heap_plan, 0, heap_path, "heap", 2, 2);
  scan_col(&heap_plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&heap_plan, 0, 1, "val", AIGEN_REL_TYPE_I32, 1);
  aigen_rel_node *heap_topn = &heap_plan.node[1];
  memset(heap_topn, 0, sizeof(*heap_topn));
  heap_topn->kind = AIGEN_REL_NODE_TOPN;
  heap_topn->u.topn.input = 0;
  heap_topn->u.topn.key_count = 1;
  heap_topn->u.topn.key_column[0] = 0;
  heap_topn->u.topn.descending[0] = 1;
  heap_topn->u.topn.limit = 2;
  heap_plan.node_count = 2;
  heap_plan.root = 1;
  expect(aigen_rel_finalize(&heap_plan, error, sizeof error),
         "finalize heap topn plan");
  aigen_rel_result heap_result;
  expect(aigen_rel_run_reference(&heap_plan, &heap_result, error,
                                 sizeof error),
         "run heap topn plan");
  if (heap_result.table) {
    char heap_out[160];
    snprintf(heap_out, sizeof heap_out, "%s.out", heap_path);
    expect(aigen_rel_write_table(heap_result.table, heap_out, error,
                                 sizeof error),
           "write heap topn output");
    FILE *heap_file = fopen(heap_out, "rb");
    char heap_text[128] = "";
    size_t heap_got =
        heap_file ? fread(heap_text, 1, sizeof(heap_text) - 1, heap_file) : 0;
    if (heap_file)
      fclose(heap_file);
    heap_text[heap_got] = '\0';
    expect(strcmp(heap_text, "5\t1\n5\t3\n") == 0,
           "heap topn stable ties");
    unlink(heap_out);
  }
  aigen_rel_result_free(&heap_result);
  unlink(heap_path);

  static aigen_rel_plan host_plan;
  memset(&host_plan, 0, sizeof host_plan);
  scan_table(&host_plan, 0, "/tmp/aigen_rel_host_unused", "host", 4, 4);
  scan_col(&host_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&host_plan, 0, 1, "amount", AIGEN_REL_TYPE_I64, 1);
  scan_col(&host_plan, 0, 2, "name", AIGEN_REL_TYPE_STR, 2);
  scan_col(&host_plan, 0, 3, "score", AIGEN_REL_TYPE_I32, 3);
  filter_node(
      &host_plan, 1, 0,
      aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LT,
                            aigen_rel_expr_column(&host_plan, 0),
                            aigen_rel_expr_const_i64(&host_plan, 0)));
  filter_node(
      &host_plan, 2, 0,
      aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GT,
                            aigen_rel_expr_const_i64(&host_plan, 100),
                            aigen_rel_expr_column(&host_plan, 1)));
  uint32_t host_like = aigen_rel_expr_binary(
      &host_plan, AIGEN_REL_EXPR_STR_LIKE,
      aigen_rel_expr_column(&host_plan, 2),
      aigen_rel_expr_const_str(&host_plan, "g%", 2));
  filter_node(&host_plan, 3, 0,
              aigen_rel_expr_unary(&host_plan, AIGEN_REL_EXPR_NOT,
                                   host_like));
  filter_node(
      &host_plan, 4, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_AND,
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LT,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 0)),
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GT,
                                aigen_rel_expr_column(&host_plan, 1),
                                aigen_rel_expr_const_i64(&host_plan, 0))));
  filter_node(
      &host_plan, 5, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_EQ,
          aigen_rel_expr_column(&host_plan, 2),
          aigen_rel_expr_const_str(&host_plan, "beta", 4)));
  filter_node(
      &host_plan, 6, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_NE,
          aigen_rel_expr_column(&host_plan, 2),
          aigen_rel_expr_const_str(&host_plan, "beta", 4)));
  filter_node(
      &host_plan, 7, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_STR_STARTS,
          aigen_rel_expr_column(&host_plan, 2),
          aigen_rel_expr_const_str(&host_plan, "g", 1)));
  filter_node(
      &host_plan, 8, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_STR_ENDS,
          aigen_rel_expr_column(&host_plan, 2),
          aigen_rel_expr_const_str(&host_plan, "ta", 2)));
  filter_node(
      &host_plan, 9, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_AND,
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GE,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 0)),
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LT,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 7))));
  filter_node(
      &host_plan, 10, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_OR,
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_EQ,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 3)),
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GT,
                                aigen_rel_expr_column(&host_plan, 1),
                                aigen_rel_expr_const_i64(&host_plan, 0))));
  filter_node(
      &host_plan, 11, 0,
      aigen_rel_expr_unary(
          &host_plan, AIGEN_REL_EXPR_NOT,
          aigen_rel_expr_binary(
              &host_plan, AIGEN_REL_EXPR_AND,
              aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GE,
                                    aigen_rel_expr_column(&host_plan, 0),
                                    aigen_rel_expr_const_i64(&host_plan, 0)),
              aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LT,
                                    aigen_rel_expr_column(&host_plan, 0),
                                    aigen_rel_expr_const_i64(&host_plan, 7)))));
  filter_node(
      &host_plan, 12, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_AND, host_like,
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GE,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 0))));
  filter_node(
      &host_plan, 13, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_AND,
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GE,
                                aigen_rel_expr_column(&host_plan, 1),
                                aigen_rel_expr_const_i64(&host_plan, -100)),
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LE,
                                aigen_rel_expr_column(&host_plan, 1),
                                aigen_rel_expr_const_i64(&host_plan, 100))));
  filter_node(
      &host_plan, 14, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_AND,
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GT,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 0)),
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LE,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 7))));
  filter_node(
      &host_plan, 15, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_AND,
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GT,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, -10)),
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LT,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 7))));
  filter_node(
      &host_plan, 16, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_AND,
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GE,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 0)),
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LE,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 7))));
  filter_node(
      &host_plan, 17, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_AND,
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GE,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, -5000000000LL)),
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LT,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 5000000000LL))));
  filter_node(
      &host_plan, 18, 0,
      aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LT,
                            aigen_rel_expr_column(&host_plan, 0),
                            aigen_rel_expr_column(&host_plan, 3)));
  filter_node(
      &host_plan, 19, 0,
      aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GE,
                            aigen_rel_expr_column(&host_plan, 0),
                            aigen_rel_expr_column(&host_plan, 3)));
  filter_node(
      &host_plan, 20, 0,
      aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_EQ,
                            aigen_rel_expr_column(&host_plan, 0),
                            aigen_rel_expr_const_i64(&host_plan, 3)));
  filter_node(
      &host_plan, 21, 0,
      aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_NE,
                            aigen_rel_expr_column(&host_plan, 0),
                            aigen_rel_expr_const_i64(&host_plan, 3)));
  filter_node(
      &host_plan, 22, 0,
      aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LE,
                            aigen_rel_expr_column(&host_plan, 0),
                            aigen_rel_expr_const_i64(&host_plan, 0)));
  filter_node(
      &host_plan, 23, 0,
      aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GT,
                            aigen_rel_expr_column(&host_plan, 0),
                            aigen_rel_expr_const_i64(&host_plan, 3)));
  filter_node(
      &host_plan, 24, 0,
      aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LE,
                            aigen_rel_expr_column(&host_plan, 0),
                            aigen_rel_expr_const_i64(&host_plan, 10)));
  uint32_t host_conj_mode = aigen_rel_expr_binary(
      &host_plan, AIGEN_REL_EXPR_OR,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_EQ,
          aigen_rel_expr_column(&host_plan, 2),
          aigen_rel_expr_const_str(&host_plan, "alpha", 5)),
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_EQ,
          aigen_rel_expr_column(&host_plan, 2),
          aigen_rel_expr_const_str(&host_plan, "gamma", 5)));
  filter_node(
      &host_plan, 25, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_AND,
          aigen_rel_expr_binary(
              &host_plan, AIGEN_REL_EXPR_AND,
              aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GE,
                                    aigen_rel_expr_column(&host_plan, 0),
                                    aigen_rel_expr_const_i64(&host_plan, 0)),
              aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_LT,
                                    aigen_rel_expr_column(&host_plan, 0),
                                    aigen_rel_expr_column(&host_plan, 3))),
          host_conj_mode));
  uint32_t host_prefix_two = aigen_rel_expr_binary(
      &host_plan, AIGEN_REL_EXPR_OR,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_STR_STARTS,
          aigen_rel_expr_column(&host_plan, 2),
          aigen_rel_expr_const_str(&host_plan, "al", 2)),
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_STR_STARTS,
          aigen_rel_expr_column(&host_plan, 2),
          aigen_rel_expr_const_str(&host_plan, "ga", 2)));
  filter_node(&host_plan, 26, 0, host_prefix_two);
  uint32_t host_prefix_mixed = aigen_rel_expr_binary(
      &host_plan, AIGEN_REL_EXPR_OR,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_STR_STARTS,
          aigen_rel_expr_column(&host_plan, 2),
          aigen_rel_expr_const_str(&host_plan, "a", 1)),
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_STR_STARTS,
          aigen_rel_expr_column(&host_plan, 2),
          aigen_rel_expr_const_str(&host_plan, "gam", 3)));
  filter_node(&host_plan, 27, 0, host_prefix_mixed);
  uint32_t host_product = aigen_rel_expr_binary(
      &host_plan, AIGEN_REL_EXPR_GE,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_MUL,
          aigen_rel_expr_column(&host_plan, 0),
          aigen_rel_expr_column(&host_plan, 3)),
      aigen_rel_expr_const_i64(&host_plan, 0));
  filter_node(&host_plan, 28, 0, host_product);
  uint32_t host_add_sub = aigen_rel_expr_binary(
      &host_plan, AIGEN_REL_EXPR_OR,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_LT,
          aigen_rel_expr_binary(
              &host_plan, AIGEN_REL_EXPR_SUB,
              aigen_rel_expr_column(&host_plan, 0),
              aigen_rel_expr_column(&host_plan, 3)),
          aigen_rel_expr_const_i64(&host_plan, -5)),
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_EQ,
          aigen_rel_expr_binary(
              &host_plan, AIGEN_REL_EXPR_ADD,
              aigen_rel_expr_column(&host_plan, 0),
              aigen_rel_expr_column(&host_plan, 3)),
          aigen_rel_expr_const_i64(&host_plan, 10)));
  filter_node(&host_plan, 29, 0, host_add_sub);
  filter_node(
      &host_plan, 30, 0,
      aigen_rel_expr_binary(
          &host_plan, AIGEN_REL_EXPR_AND,
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GT,
                                aigen_rel_expr_column(&host_plan, 1),
                                aigen_rel_expr_const_i64(&host_plan,
                                                         -5000000000LL)),
          aigen_rel_expr_binary(&host_plan, AIGEN_REL_EXPR_GE,
                                aigen_rel_expr_column(&host_plan, 0),
                                aigen_rel_expr_const_i64(&host_plan, 0))));
  host_plan.root = 24;
  expect(aigen_rel_finalize(&host_plan, error, sizeof error),
         "finalize host filter plan");
  int32_t host_ids[4] = {3, -10, 7, 0};
  int64_t host_amounts[4] = {-100, 150, 50, -200};
  static const char host_text[] = "alpha beta gamma delta";
  aigen_raw_slice host_slices[4] = {
      {0, 5}, {6, 4}, {11, 5}, {17, 5}};
  int32_t host_scores[4] = {7, 50, -100, 3};
  const void *host_columns[4] = {host_ids, host_amounts, host_slices,
                                 host_scores};
  const char *host_bases[4] = {NULL, NULL, host_text, NULL};
  aigen_rel_host_filter host_filter;
  uint64_t host_sel[4];
  uint64_t host_rows = 0;
  expect(aigen_rel_host_filter_compile(&host_plan, 1, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_COMPARE &&
             aigen_rel_host_filter_vector_compare(&host_filter),
         "host filter compiles i32 comparison with SSE2 vector path");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 1,
         "host filter i32 signed comparison");
  uint64_t host_input_sel[3] = {2, 1, 0};
  aigen_rel_host_filter_apply(&host_filter, 3, host_columns, host_bases,
                              host_input_sel, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 1,
         "host filter selection maps physical rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 2, &host_filter) &&
             !aigen_rel_host_filter_vector_compare(&host_filter),
         "host filter compiles swapped i64 comparison with scalar path");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 3 && host_sel[0] == 0 && host_sel[1] == 2 &&
             host_sel[2] == 3,
         "host filter swapped operand mapping");
  expect(aigen_rel_host_filter_compile(&host_plan, 3, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_LIKE &&
             host_filter.like_negate == 1,
         "host filter compiles negated LIKE");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 3 && host_sel[0] == 0 && host_sel[1] == 1 &&
             host_sel[2] == 3,
         "host filter negated LIKE rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 4, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_CONJUNCTION,
         "host filter compiles numeric conjunction across wide columns");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 1,
         "host wide conjunction maps matching rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 5, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_STR_CMP,
         "host filter compiles string equality");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 1,
         "host filter string equality rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 6, &host_filter),
         "host filter compiles string inequality");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 3 && host_sel[0] == 0 && host_sel[1] == 2 &&
             host_sel[2] == 3,
         "host filter string inequality rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 7, &host_filter),
         "host filter compiles string prefix");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 2,
         "host filter string prefix rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 8, &host_filter),
         "host filter compiles string suffix");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 1 && host_sel[1] == 3,
         "host filter string suffix rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 9, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_RANGE,
         "host range filter compiles same-column int32 range");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 0 && host_sel[1] == 3,
         "host range filter int32 rows");
  aigen_rel_host_filter_apply(&host_filter, 3, host_columns, host_bases,
                              host_input_sel, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 0,
         "host range filter maps selection rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 10, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_EXPR,
         "host expression filter compiles numeric OR");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 3 && host_sel[0] == 0 && host_sel[1] == 1 &&
             host_sel[2] == 2,
         "host expression numeric OR rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 11, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_EXPR,
         "host expression filter compiles negated range");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 1 && host_sel[1] == 2,
         "host expression negated range rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 12, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_DNF,
         "host filter compiles LIKE conjunction as DNF");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 2,
         "host DNF LIKE conjunction rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 25, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_CONJUNCTION &&
             aigen_rel_host_filter_vector_compare(&host_filter),
         "host filter compiles numeric and string conjunction");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 0,
         "host conjunction keeps matching row");
  uint64_t host_conj_sel[3] = {2, 0, 1};
  aigen_rel_host_filter_apply(&host_filter, 3, host_columns, host_bases,
                              host_conj_sel, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 0,
         "host conjunction maps selection rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 13, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_RANGE,
         "host range filter compiles same-column i64 range");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 0 && host_sel[1] == 2,
         "host range filter i64 rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 14, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_RANGE,
         "host range filter compiles GT/LE bounds");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 0 && host_sel[1] == 2,
         "host range filter GT/LE rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 15, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_RANGE,
         "host range filter compiles GT/LT bounds");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 0 && host_sel[1] == 3,
         "host range filter GT/LT rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 16, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_RANGE,
         "host range filter compiles GE/LE bounds");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 3 && host_sel[0] == 0 && host_sel[1] == 2 &&
             host_sel[2] == 3,
         "host range filter GE/LE rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 17, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_RANGE,
         "host range filter compiles wide int64 bounds on i32 column");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 4 && host_sel[0] == 0 && host_sel[1] == 1 &&
             host_sel[2] == 2 && host_sel[3] == 3,
         "host range filter wide bounds fall back to scalar");
  expect(aigen_rel_host_filter_compile(&host_plan, 18, &host_filter) &&
             aigen_rel_host_filter_vector_compare(&host_filter),
         "host compare compiles column LT with SSE2 vector path");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 3 && host_sel[0] == 0 && host_sel[1] == 1 &&
             host_sel[2] == 3,
         "host compare column LT rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 19, &host_filter) &&
             aigen_rel_host_filter_vector_compare(&host_filter),
         "host compare compiles column GE with SSE2 vector path");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 2,
         "host compare column GE rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 20, &host_filter) &&
             aigen_rel_host_filter_vector_compare(&host_filter),
         "host compare compiles constant EQ with SSE2 vector path");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 0,
         "host compare constant EQ rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 21, &host_filter) &&
             aigen_rel_host_filter_vector_compare(&host_filter),
         "host compare compiles constant NE with SSE2 vector path");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 3 && host_sel[0] == 1 && host_sel[1] == 2 &&
             host_sel[2] == 3,
         "host compare constant NE rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 22, &host_filter) &&
             aigen_rel_host_filter_vector_compare(&host_filter),
         "host compare compiles constant LE with SSE2 vector path");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 1 && host_sel[1] == 3,
         "host compare constant LE rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 23, &host_filter) &&
             aigen_rel_host_filter_vector_compare(&host_filter),
         "host compare compiles constant GT with SSE2 vector path");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 1 && host_sel[0] == 2,
         "host compare constant GT rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 24, &host_filter) &&
             aigen_rel_host_filter_vector_compare(&host_filter),
         "host compare compiles dense all-pass mask");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 4 && host_sel[0] == 0 && host_sel[1] == 1 &&
             host_sel[2] == 2 && host_sel[3] == 3,
         "host compare dense all-pass rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 26, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_PREFIX,
         "host prefix filter compiles two-byte prefixes");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 0 && host_sel[1] == 2,
         "host prefix two-byte filter rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 27, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_PREFIX,
         "host prefix filter compiles mixed-length prefixes");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 0 && host_sel[1] == 2,
         "host prefix mixed-length rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 28, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_EXPR,
         "host expression filter compiles numeric product");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 0 && host_sel[1] == 3,
         "host expression product rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 29, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_EXPR,
         "host expression filter compiles add/sub disjunction");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 2 && host_sel[0] == 0 && host_sel[1] == 1,
         "host expression add/sub rows");
  expect(aigen_rel_host_filter_compile(&host_plan, 30, &host_filter) &&
             host_filter.kind == AIGEN_REL_HOST_FILTER_CONJUNCTION,
         "host conjunction compiles wide constant bounds");
  aigen_rel_host_filter_apply(&host_filter, 4, host_columns, host_bases,
                              NULL, host_sel, &host_rows);
  expect(host_rows == 3 && host_sel[0] == 0 && host_sel[1] == 2 &&
             host_sel[2] == 3,
         "host wide constant conjunction rows");

  static aigen_rel_plan host_project_plan;
  memset(&host_project_plan, 0, sizeof host_project_plan);
  scan_table(&host_project_plan, 0, "/tmp/aigen_rel_project_unused", "proj", 3, 3);
  scan_col(&host_project_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&host_project_plan, 0, 1, "amount", AIGEN_REL_TYPE_I64, 1);
  scan_col(&host_project_plan, 0, 2, "name", AIGEN_REL_TYPE_STR, 2);
  aigen_rel_node *host_project_node = &host_project_plan.node[1];
  memset(host_project_node, 0, sizeof(*host_project_node));
  host_project_node->kind = AIGEN_REL_NODE_PROJECT;
  host_project_node->u.project.input = 0;
  host_project_node->u.project.count = 5;
  host_project_node->u.project.expr[0] =
      aigen_rel_expr_column(&host_project_plan, 0);
  host_project_node->u.project.expr[1] =
      aigen_rel_expr_column(&host_project_plan, 1);
  host_project_node->u.project.expr[2] =
      aigen_rel_expr_const_i64(&host_project_plan, 7);
  host_project_node->u.project.expr[3] = aigen_rel_expr_substr(
      &host_project_plan, aigen_rel_expr_column(&host_project_plan, 2), 1, 3);
  host_project_node->u.project.expr[4] = aigen_rel_expr_binary(
      &host_project_plan, AIGEN_REL_EXPR_DIV_F64,
      aigen_rel_expr_column(&host_project_plan, 1),
      aigen_rel_expr_const_i64(&host_project_plan, 100));
  host_project_plan.node_count = 2;
  host_project_plan.root = 1;
  expect(aigen_rel_finalize(&host_project_plan, error, sizeof error),
         "finalize host project plan");
  aigen_rel_host_project host_project;
  expect(aigen_rel_host_project_compile(&host_project_plan, 1, &host_project) &&
             host_project.count == 5,
         "host project compiles columns/constants/substr/numeric");
  int32_t project_ids[4] = {3, -10, 7, 0};
  int64_t project_amounts[4] = {-100, 150, 50, -200};
  const void *project_in_col[3] = {project_ids, project_amounts, host_slices};
  const char *project_in_base[3] = {NULL, NULL, host_text};
  int32_t project_out_ids[4];
  int64_t project_out_amounts[4];
  int64_t project_out_const[4];
  aigen_raw_slice project_out_substr[4];
  double project_out_div[4];
  void *project_out_col[5] = {project_out_ids, project_out_amounts,
                              project_out_const, project_out_substr,
                              project_out_div};
  const char *project_out_base[5] = {NULL, NULL, NULL, host_text, NULL};
  aigen_rel_host_project_apply(
      &host_project_plan, &host_project, 1, 4, project_in_col, project_in_base, NULL,
      project_out_col, project_out_base);
  expect(project_out_ids[0] == 3 && project_out_ids[1] == -10 &&
             project_out_ids[2] == 7 && project_out_ids[3] == 0,
         "host project copies i32 column");
  expect(project_out_amounts[0] == -100 && project_out_amounts[1] == 150 &&
             project_out_amounts[2] == 50 && project_out_amounts[3] == -200,
         "host project copies i64 column");
  expect(project_out_const[0] == 7 && project_out_const[3] == 7,
         "host project fills constant column");
  expect(project_out_substr[0].length == 3 &&
             memcmp(host_text + project_out_substr[0].offset, "lph", 3) == 0 &&
             project_out_substr[2].length == 3 &&
             memcmp(host_text + project_out_substr[2].offset, "amm", 3) == 0,
         "host project computes substrings");
  expect(project_out_div[0] == -1.0 && project_out_div[1] == 1.5 &&
             project_out_div[2] == 0.5 && project_out_div[3] == -2.0,
         "host project evaluates numeric expressions");
  uint64_t project_sel[3] = {2, 0, 3};
  aigen_rel_host_project_apply(
      &host_project_plan, &host_project, 1, 3, project_in_col, project_in_base,
      project_sel, project_out_col, project_out_base);
  expect(project_out_ids[0] == 7 && project_out_ids[1] == 3 &&
             project_out_ids[2] == 0 &&
             project_out_amounts[0] == 50 && project_out_amounts[1] == -100 &&
             project_out_amounts[2] == -200,
         "host project maps selection rows");
  expect(project_out_substr[0].length == 3 &&
             memcmp(host_text + project_out_substr[0].offset, "amm", 3) == 0 &&
             project_out_substr[1].length == 3 &&
             memcmp(host_text + project_out_substr[1].offset, "lph", 3) == 0 &&
             project_out_substr[2].length == 3 &&
             memcmp(host_text + project_out_substr[2].offset, "elt", 3) == 0,
         "host project maps selected substrings");

  char rank_path[128];
  snprintf(rank_path, sizeof rank_path, "/tmp/aigen_rel_topn_rank_%ld.tsv",
           (long)getpid());
  write_file(rank_path,
             "-300\tbeta\t1\n-300\talpha\t2\n500\talpha\t3\n-1\tbeta\t4\n"
             "-300\tbeta\t5\n300\talpha\t6\n500\talpha\t7\n270\tbeta\t8\n"
             "-700\tgamma\t9\n");
  static aigen_rel_plan rank_plan;
  memset(&rank_plan, 0, sizeof rank_plan);
  scan_table(&rank_plan, 0, rank_path, "rank", 3, 3);
  scan_col(&rank_plan, 0, 0, "key", AIGEN_REL_TYPE_I64, 0);
  scan_col(&rank_plan, 0, 1, "tag", AIGEN_REL_TYPE_STR, 1);
  scan_col(&rank_plan, 0, 2, "val", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *rank_topn = &rank_plan.node[1];
  memset(rank_topn, 0, sizeof(*rank_topn));
  rank_topn->kind = AIGEN_REL_NODE_TOPN;
  rank_topn->u.topn.input = 0;
  rank_topn->u.topn.key_count = 2;
  rank_topn->u.topn.key_column[0] = 1;
  rank_topn->u.topn.descending[0] = 0;
  rank_topn->u.topn.key_column[1] = 0;
  rank_topn->u.topn.descending[1] = 1;
  rank_topn->u.topn.limit = UINT32_MAX;
  rank_plan.node_count = 2;
  rank_plan.root = 1;
  expect(aigen_rel_finalize(&rank_plan, error, sizeof error),
         "finalize ranked topn plan");
  aigen_rel_result rank_result;
  expect(aigen_rel_run_reference(&rank_plan, &rank_result, error,
                                 sizeof error),
         "run ranked topn plan");
  if (rank_result.table) {
    char rank_out[160];
    snprintf(rank_out, sizeof rank_out, "%s.out", rank_path);
    expect(aigen_rel_write_table(rank_result.table, rank_out, error,
                                 sizeof error),
           "write ranked topn output");
    FILE *rank_file = fopen(rank_out, "rb");
    char rank_text[512] = "";
    size_t rank_got =
        rank_file ? fread(rank_text, 1, sizeof(rank_text) - 1, rank_file) : 0;
    if (rank_file)
      fclose(rank_file);
    rank_text[rank_got] = '\0';
    expect(strcmp(rank_text,
                  "500\talpha\t3\n500\talpha\t7\n300\talpha\t6\n"
                  "-300\talpha\t2\n270\tbeta\t8\n-1\tbeta\t4\n"
                  "-300\tbeta\t1\n-300\tbeta\t5\n-700\tgamma\t9\n") == 0,
           "ranked topn string and signed key order with stable ties");
    unlink(rank_out);
  }
  aigen_rel_result_free(&rank_result);
  unlink(rank_path);
  unlink(raw_path);

  expect(plan.node_count == 6,
         "no cross-side filter plan keeps node count");
  static aigen_rel_plan push_plan;
  memset(&push_plan, 0, sizeof push_plan);
  scan_table(&push_plan, 0, left_path, "left", 4, 4);
  scan_col(&push_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&push_plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&push_plan, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&push_plan, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  scan_table(&push_plan, 1, right_path, "right", 3, 3);
  scan_col(&push_plan, 1, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&push_plan, 1, 1, "tag", AIGEN_REL_TYPE_STR, 1);
  scan_col(&push_plan, 1, 2, "cost", AIGEN_REL_TYPE_DEC2, 2);
  aigen_rel_node *left_project = &push_plan.node[2];
  memset(left_project, 0, sizeof(*left_project));
  left_project->kind = AIGEN_REL_NODE_PROJECT;
  left_project->u.project.input = 0;
  left_project->u.project.count = 4;
  for (uint32_t column = 0; column < 4; ++column)
    left_project->u.project.expr[column] =
        aigen_rel_expr_column(&push_plan, column);
  aigen_rel_node *right_project = &push_plan.node[3];
  memset(right_project, 0, sizeof(*right_project));
  right_project->kind = AIGEN_REL_NODE_PROJECT;
  right_project->u.project.input = 1;
  right_project->u.project.count = 3;
  for (uint32_t column = 0; column < 3; ++column)
    right_project->u.project.expr[column] =
        aigen_rel_expr_column(&push_plan, column);
  join_node(&push_plan, 4, AIGEN_REL_JOIN_INNER, 2, 3,
            aigen_rel_expr_column(&push_plan, 0),
            aigen_rel_expr_column(&push_plan, 0));
  for (uint8_t column = 0; column < 4; ++column)
    join_map(&push_plan, 4, 0, column);
  join_map(&push_plan, 4, 1, 1);
  join_map(&push_plan, 4, 1, 2);
  uint32_t name_eq_a = aigen_rel_expr_binary(
      &push_plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_column(&push_plan, 3),
      aigen_rel_expr_const_str(&push_plan, "a", 1));
  uint32_t grp_eq_10 = aigen_rel_expr_binary(
      &push_plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_column(&push_plan, 1),
      aigen_rel_expr_const_i64(&push_plan, 10));
  uint32_t tag_eq_x = aigen_rel_expr_binary(
      &push_plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_column(&push_plan, 4),
      aigen_rel_expr_const_str(&push_plan, "x", 1));
  uint32_t term_left =
      aigen_rel_expr_binary(&push_plan, AIGEN_REL_EXPR_AND, name_eq_a,
                            grp_eq_10);
  uint32_t term_a = aigen_rel_expr_binary(
      &push_plan, AIGEN_REL_EXPR_AND, term_left, tag_eq_x);
  uint32_t name_eq_c = aigen_rel_expr_binary(
      &push_plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_column(&push_plan, 3),
      aigen_rel_expr_const_str(&push_plan, "c", 1));
  uint32_t grp_eq_20 = aigen_rel_expr_binary(
      &push_plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_column(&push_plan, 1),
      aigen_rel_expr_const_i64(&push_plan, 20));
  uint32_t tag_eq_z = aigen_rel_expr_binary(
      &push_plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_column(&push_plan, 4),
      aigen_rel_expr_const_str(&push_plan, "z", 1));
  uint32_t term_right =
      aigen_rel_expr_binary(&push_plan, AIGEN_REL_EXPR_AND, name_eq_c,
                            grp_eq_20);
  uint32_t term_b = aigen_rel_expr_binary(
      &push_plan, AIGEN_REL_EXPR_AND, term_right, tag_eq_z);
  uint32_t push_predicate = aigen_rel_expr_binary(
      &push_plan, AIGEN_REL_EXPR_OR, term_a, term_b);
  filter_node(&push_plan, 5, 4, push_predicate);
  push_plan.node_count = 6;
  push_plan.root = 5;
  expect(aigen_rel_finalize(&push_plan, error, sizeof error),
         "finalize cross-side OR pushdown plan");
  expect(push_plan.node_count == 8,
         "cross-side OR pushdown inserts side filters");
  aigen_rel_result push_result;
  expect(aigen_rel_run_reference(&push_plan, &push_result, error,
                                 sizeof error),
         "run cross-side OR pushdown reference");
  if (push_result.table) {
    expect(push_result.table->rows == 1,
           "pushdown preserves filtered row count");
    if (push_result.table->rows == 1) {
      expect(((const int32_t *)push_result.table->data[0])[0] == 1,
             "pushdown preserves id");
      const aigen_raw_slice *name_slice =
          &((const aigen_raw_slice *)push_result.table->data[3])[0];
      expect(name_slice->length == 1 &&
                 push_result.table->base[3][name_slice->offset] == 'a',
             "pushdown preserves string predicate");
      const aigen_raw_slice *tag_slice =
          &((const aigen_raw_slice *)push_result.table->data[4])[0];
      expect(tag_slice->length == 1 &&
                 push_result.table->base[4][tag_slice->offset] == 'x',
             "pushdown preserves right string predicate");
    }
  }
  aigen_rel_result_free(&push_result);

  static aigen_rel_plan limit_plan;
  optimizer_join_base(&limit_plan, left_path, right_path);
  uint32_t right_tag = aigen_rel_expr_column(&limit_plan, 1);
  uint32_t tag_x = aigen_rel_expr_binary(
      &limit_plan, AIGEN_REL_EXPR_EQ, right_tag,
      aigen_rel_expr_const_str(&limit_plan, "x", 1));
  filter_node(&limit_plan, 3, 2, tag_x);
  limit_plan.node_count = 4;
  limit_plan.root = 3;
  expect(aigen_rel_finalize(&limit_plan, error, sizeof error) &&
             limit_plan.node_count == 4,
         "single-side filter above scan join stays unoptimized");

  optimizer_join_base(&limit_plan, left_path, right_path);
  uint32_t terms[9];
  for (uint32_t i = 0; i < 9; ++i)
    terms[i] = aigen_rel_expr_binary(
        &limit_plan, AIGEN_REL_EXPR_EQ,
        aigen_rel_expr_column(&limit_plan, i & 1),
        aigen_rel_expr_const_str(&limit_plan, i & 1 ? "x" : "a", 1));
  uint32_t or_pred = terms[0];
  for (uint32_t i = 1; i < 9; ++i)
    or_pred = aigen_rel_expr_binary(&limit_plan, AIGEN_REL_EXPR_OR, or_pred,
                                    terms[i]);
  filter_node(&limit_plan, 3, 2, or_pred);
  limit_plan.node_count = 4;
  limit_plan.root = 3;
  expect(aigen_rel_finalize(&limit_plan, error, sizeof error) &&
             limit_plan.node_count == 4,
         "OR terms beyond DNF budget skip pushdown");

  optimizer_join_base(&limit_plan, left_path, right_path);
  uint32_t left_group = AIGEN_REL_INVALID;
  for (uint32_t i = 0; i < 3; ++i)
    left_group = left_group == AIGEN_REL_INVALID
                     ? aigen_rel_expr_binary(
                           &limit_plan, AIGEN_REL_EXPR_EQ,
                           aigen_rel_expr_column(&limit_plan, 0),
                           aigen_rel_expr_const_str(&limit_plan, "a", 1))
                     : aigen_rel_expr_binary(
                           &limit_plan, AIGEN_REL_EXPR_OR, left_group,
                           aigen_rel_expr_binary(
                               &limit_plan, AIGEN_REL_EXPR_EQ,
                               aigen_rel_expr_column(&limit_plan, 0),
                               aigen_rel_expr_const_str(&limit_plan, "a", 1)));
  uint32_t right_group = AIGEN_REL_INVALID;
  for (uint32_t i = 0; i < 3; ++i)
    right_group = right_group == AIGEN_REL_INVALID
                      ? aigen_rel_expr_binary(
                            &limit_plan, AIGEN_REL_EXPR_EQ,
                            aigen_rel_expr_column(&limit_plan, 1),
                            aigen_rel_expr_const_str(&limit_plan, "x", 1))
                      : aigen_rel_expr_binary(
                            &limit_plan, AIGEN_REL_EXPR_OR, right_group,
                            aigen_rel_expr_binary(
                                &limit_plan, AIGEN_REL_EXPR_EQ,
                                aigen_rel_expr_column(&limit_plan, 1),
                                aigen_rel_expr_const_str(&limit_plan, "x", 1)));
  uint32_t split_pred = aigen_rel_expr_binary(
      &limit_plan, AIGEN_REL_EXPR_AND, left_group, right_group);
  filter_node(&limit_plan, 3, 2, split_pred);
  limit_plan.node_count = 4;
  limit_plan.root = 3;
  expect(aigen_rel_finalize(&limit_plan, error, sizeof error) &&
             limit_plan.node_count == 4,
         "AND cross-product beyond DNF budget skips pushdown");

  optimizer_join_base(&limit_plan, left_path, right_path);
  uint32_t wide_term = AIGEN_REL_INVALID;
  for (uint32_t i = 0; i < 9; ++i) {
    uint32_t literal = aigen_rel_expr_binary(
        &limit_plan, AIGEN_REL_EXPR_EQ,
        aigen_rel_expr_column(&limit_plan, 1),
        aigen_rel_expr_const_str(&limit_plan, "x", 1));
    wide_term = i == 0 ? literal
                       : aigen_rel_expr_binary(&limit_plan, AIGEN_REL_EXPR_AND,
                                               wide_term, literal);
  }
  filter_node(&limit_plan, 3, 2, wide_term);
  limit_plan.node_count = 4;
  limit_plan.root = 3;
  expect(aigen_rel_finalize(&limit_plan, error, sizeof error) &&
             limit_plan.node_count == 4,
         "term beyond DNF literal budget skips pushdown");

  optimizer_join_base(&limit_plan, left_path, right_path);
  uint32_t pair_term = aigen_rel_expr_binary(
      &limit_plan, AIGEN_REL_EXPR_AND,
      aigen_rel_expr_binary(
          &limit_plan, AIGEN_REL_EXPR_EQ,
          aigen_rel_expr_column(&limit_plan, 0),
          aigen_rel_expr_const_str(&limit_plan, "a", 1)),
      aigen_rel_expr_binary(
          &limit_plan, AIGEN_REL_EXPR_EQ,
          aigen_rel_expr_column(&limit_plan, 1),
          aigen_rel_expr_const_str(&limit_plan, "x", 1)));
  uint32_t partial_term = aigen_rel_expr_binary(
      &limit_plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_column(&limit_plan, 0),
      aigen_rel_expr_const_str(&limit_plan, "c", 1));
  filter_node(&limit_plan, 3, 2,
              aigen_rel_expr_binary(&limit_plan, AIGEN_REL_EXPR_OR, pair_term,
                                    partial_term));
  limit_plan.node_count = 4;
  limit_plan.root = 3;
  expect(aigen_rel_finalize(&limit_plan, error, sizeof error) &&
             limit_plan.node_count == 4,
         "term without both sides skips scan pushdown");

  aigen_rel_plan q17_plan;
  expect(aigen_rel_q17_plan(&q17_plan, "/tmp", error, sizeof error),
         "q17 plan builds");
  expect(q17_plan.node_count == 9 && q17_plan.root == 8 &&
             q17_plan.node[3].kind == AIGEN_REL_NODE_JOIN &&
             q17_plan.node[3].u.join.left == 0 &&
             q17_plan.node[3].u.join.right == 2 &&
             q17_plan.node[4].kind == AIGEN_REL_NODE_GROUP &&
             q17_plan.node[4].u.group.input == 3 &&
             q17_plan.node[5].kind == AIGEN_REL_NODE_JOIN &&
             q17_plan.node[5].u.join.left == 3 &&
             q17_plan.node[5].u.join.right == 4,
         "q17 plan joins filtered parts before grouping");

  aigen_rel_plan q21_plan;
  expect(aigen_rel_q21_plan(&q21_plan, "/tmp", error, sizeof error),
         "q21 plan builds");
  expect(q21_plan.node_count == 18 && q21_plan.root == 17 &&
             q21_plan.node[7].kind == AIGEN_REL_NODE_JOIN &&
             q21_plan.node[7].u.join.kind == AIGEN_REL_JOIN_INNER &&
             q21_plan.node[7].u.join.left == 3 &&
             q21_plan.node[7].u.join.right == 6 &&
             q21_plan.node[7].u.join.map_count == 4 &&
             q21_plan.node[8].u.filter.input == 7 &&
             q21_plan.node[9].u.group.input == 8 &&
             q21_plan.node[11].u.group.input == 7,
         "q21 plan joins F orders into lineitem before both groups");

  unlink(left_path);
  unlink(right_path);
  unlink(out_path);
  if (failures != 0) {
    fprintf(stderr, "%d rel reference test(s) failed\n", failures);
    return 1;
  }
  puts("rel reference tests passed");
  return 0;
}
