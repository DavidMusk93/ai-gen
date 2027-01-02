#define _POSIX_C_SOURCE 200809L
#include "aigen_flow_lane.h"
#include "aigen_rel_exec.h"
#include "aigen_rel_codegen.h"
#include "aigen_rel_lane.h"
#include "aigen_rel_policy.h"
#include "aigen_rel_tpch.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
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

static char *read_file(const char *path) {
  FILE *file = fopen(path, "rb");
  if (!file)
    return NULL;
  fseek(file, 0, SEEK_END);
  long size = ftell(file);
  fseek(file, 0, SEEK_SET);
  if (size < 0) {
    fclose(file);
    return NULL;
  }
  char *text = malloc((size_t)size + 1);
  if (!text) {
    fclose(file);
    return NULL;
  }
  size_t got = fread(text, 1, (size_t)size, file);
  text[got] = '\0';
  fclose(file);
  return text;
}

static void scan_table(aigen_rel_plan *plan, uint32_t node, const char *path,
                       uint32_t field_count, uint32_t column_count) {
  aigen_rel_node *spec = &plan->node[node];
  memset(spec, 0, sizeof(*spec));
  spec->kind = AIGEN_REL_NODE_SCAN;
  spec->u.scan.path = path;
  spec->u.scan.table_name = "fixture";
  spec->u.scan.field_count = field_count;
  spec->u.scan.column_count = column_count;
}

static void scan_col(aigen_rel_plan *plan, uint32_t node, uint32_t column,
                     const char *name, aigen_rel_type type, uint32_t field) {
  plan->node[node].u.scan.columns[column].name = name;
  plan->node[node].u.scan.columns[column].type = type;
  plan->node[node].u.scan.columns[column].field = field;
}

static int run_lane(const aigen_rel_plan *plan, int native,
                    aigen_rel_result *result, char *error, size_t capacity) {
  aigen_rel_lane *lane = NULL;
  if (!aigen_rel_lane_prepare(plan, native, &lane, error, capacity))
    return 0;
  int ok = aigen_rel_lane_run(lane, plan, result, error, capacity);
  char release_error[256] = "";
  int released = aigen_rel_lane_release(lane, release_error,
                                        sizeof(release_error));
  if (!released) {
    fprintf(stderr, "release error: %s\n", release_error);
    if (ok)
      aigen_rel_result_free(result);
    return 0;
  }
  return ok;
}

static void check_plan_against_reference(const aigen_rel_plan *plan,
                                         const char *out_prefix,
                                         const char *expected_text) {
  char error[512] = "";
  aigen_rel_result reference;
  expect(aigen_rel_run_reference(plan, &reference, error, sizeof error),
         "reference run");
  if (!reference.table) {
    fprintf(stderr, "reference error: %s\n", error);
    return;
  }
  uint64_t digest = aigen_rel_digest(reference.table);
  uint64_t rows = reference.table->rows;
  if (expected_text) {
    char path[160];
    snprintf(path, sizeof path, "%s-reference.tsv", out_prefix);
    expect(aigen_rel_write_table(reference.table, path, error, sizeof error),
           "reference sink");
    char *text = read_file(path);
    expect(text && strcmp(text, expected_text) == 0,
           "reference expected answer");
    free(text);
    unlink(path);
  }
  aigen_rel_result_free(&reference);
  for (int native = 0; native < 2; ++native) {
    aigen_rel_result actual;
    if (!run_lane(plan, native, &actual, error, sizeof error)) {
      fprintf(stderr, "lane error (native=%d): %s\n", native, error);
      expect(0, "lane run");
      continue;
    }
    expect(actual.table != NULL && actual.table->rows == rows,
           "lane row count");
    expect(actual.table && aigen_rel_digest(actual.table) == digest,
           "lane digest matches reference");
    if (expected_text) {
      char path[160];
      snprintf(path, sizeof path, "%s-lane%d.tsv", out_prefix, native);
      expect(aigen_rel_write_table(actual.table, path, error, sizeof error),
             "lane sink");
      char *text = read_file(path);
      expect(text && strcmp(text, expected_text) == 0,
             "lane expected answer");
      free(text);
      unlink(path);
    }
    aigen_rel_result_free(&actual);
  }
}

static void q2_fixture(void) {
  char directory[128];
  snprintf(directory, sizeof directory, "/tmp/aigen_rel_q2_%ld",
           (long)getpid());
  mkdir(directory, 0700);
  char paths[5][200];
  const char *files[5] = {"region", "nation", "supplier", "part", "partsupp"};
  for (int index = 0; index < 5; ++index)
    snprintf(paths[index], sizeof paths[index], "%s/%s.tsv", directory,
             files[index]);
  write_file(paths[0], "0\tASIA\n1\tEUROPE\n");
  write_file(paths[1], "0\tFRANCE\t1\n1\tEGYPT\t0\n2\tGERMANY\t1\n");
  write_file(paths[2],
             "1\tSupplier#1\tAddr1\t0\t555-1\t100.00\tComment1\n"
             "2\tSupplier#2\tAddr2\t2\t555-2\t200.00\tComment2\n"
             "3\tSupplier#3\tAddr3\t1\t555-3\t300.00\tComment3\n");
  write_file(paths[3],
             "1\t15\tSMALL BRASS\tM#1\n"
             "2\t15\tSTEEL BRASS\tM#2\n"
             "3\t16\tSMALL BRASS\tM#3\n"
             "4\t15\tMEDIUM STEEL\tM#4\n"
             "5\t15\tTINY BRASS\tM#1\n");
  write_file(paths[4],
             "1\t1\t10.00\n1\t2\t10.00\n1\t3\t5.00\n"
             "2\t1\t7.50\n2\t2\t8.00\n"
             "3\t1\t1.00\n"
             "5\t1\t9.00\n5\t2\t9.00\n");

  static aigen_rel_plan plan;
  char error[512] = "";
  expect(aigen_rel_q2_plan(&plan, directory, error, sizeof error),
         "q2 fixture plan finalize");
  const char *expected =
      "200.00\tSupplier#2\tGERMANY\t1\tM#1\tAddr2\t555-2\tComment2\n"
      "200.00\tSupplier#2\tGERMANY\t5\tM#1\tAddr2\t555-2\tComment2\n"
      "100.00\tSupplier#1\tFRANCE\t1\tM#1\tAddr1\t555-1\tComment1\n"
      "100.00\tSupplier#1\tFRANCE\t2\tM#2\tAddr1\t555-1\tComment1\n"
      "100.00\tSupplier#1\tFRANCE\t5\tM#1\tAddr1\t555-1\tComment1\n";
  char prefix[160];
  snprintf(prefix, sizeof prefix, "%s/q2", directory);
  check_plan_against_reference(&plan, prefix, expected);
  for (int index = 0; index < 5; ++index)
    unlink(paths[index]);
  rmdir(directory);
}

static void operator_fixture(void) {
  char left_path[128], right_path[128];
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_kleft_%ld.tsv",
           (long)getpid());
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_kright_%ld.tsv",
           (long)getpid());
  write_file(left_path,
             "1\t10\t100\talpha\n2\t10\t200\tbeta\n"
             "3\t20\t150\talpine\n4\t30\t50\tgamma\n");
  write_file(right_path,
             "1\tx\t12.50\n1\ty\t13.00\n2\tz\t7.25\n9\tw\t1.00\n");
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, left_path, 4, 4);
  scan_col(&plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&plan, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  scan_table(&plan, 1, right_path, 3, 3);
  scan_col(&plan, 1, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 1, 1, "tag", AIGEN_REL_TYPE_STR, 1);
  scan_col(&plan, 1, 2, "cost", AIGEN_REL_TYPE_DEC2, 2);

  uint32_t name = aigen_rel_expr_column(&plan, 3);
  uint32_t alpha = aigen_rel_expr_const_str(&plan, "al", 2);
  uint32_t starts =
      aigen_rel_expr_binary(&plan, AIGEN_REL_EXPR_STR_STARTS, name, alpha);
  uint32_t gamma = aigen_rel_expr_const_str(&plan, "gamma", 5);
  uint32_t equals =
      aigen_rel_expr_binary(&plan, AIGEN_REL_EXPR_EQ, name, gamma);
  uint32_t predicate =
      aigen_rel_expr_binary(&plan, AIGEN_REL_EXPR_OR, starts, equals);
  aigen_rel_node *filter = &plan.node[2];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate = predicate;

  aigen_rel_node *inner = &plan.node[3];
  memset(inner, 0, sizeof(*inner));
  inner->kind = AIGEN_REL_NODE_JOIN;
  inner->u.join.kind = AIGEN_REL_JOIN_INNER;
  inner->u.join.left = 2;
  inner->u.join.right = 1;
  inner->u.join.key_count = 1;
  inner->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  inner->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  inner->u.join.map_count = 2;
  inner->u.join.out_side[0] = 0;
  inner->u.join.out_column[0] = 0;
  inner->u.join.out_side[1] = 1;
  inner->u.join.out_column[1] = 2;

  aigen_rel_node *group = &plan.node[4];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 3;
  group->u.group.group_count = 1;
  group->u.group.group_key[0] = aigen_rel_expr_column(&plan, 0);
  group->u.group.aggregate_count = 4;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[1].expr = aigen_rel_expr_column(&plan, 1);
  group->u.group.aggregate[2].kind = AIGEN_REL_AGG_MIN;
  group->u.group.aggregate[2].expr = aigen_rel_expr_column(&plan, 1);
  group->u.group.aggregate[3].kind = AIGEN_REL_AGG_MAX;
  group->u.group.aggregate[3].expr = aigen_rel_expr_column(&plan, 1);

  aigen_rel_node *topn = &plan.node[5];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 4;
  topn->u.topn.key_count = 1;
  topn->u.topn.key_column[0] = 0;
  topn->u.topn.limit = 5;

  plan.node_count = 6;
  plan.root = 5;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize operator plan");
  if (error[0])
    fprintf(stderr, "operator finalize error: %s\n", error);
  check_plan_against_reference(&plan, "/tmp/aigen_rel_kops",
                               "1\t2\t2550\t12.50\t13.00\n");

  /* SEMI and ANTI reuse the filtered left side and right side. */
  plan.node[3].u.join.kind = AIGEN_REL_JOIN_SEMI;
  plan.node[3].u.join.map_count = 0;
  plan.node_count = 4;
  plan.root = 3;
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize kernel semi plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_ksemi", NULL);
  if (plan.node_count < 4)
    expect(0, "semi plan node count");

  plan.node[3].u.join.kind = AIGEN_REL_JOIN_ANTI;
  plan.node[3].u.join.map_count = 0;
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize kernel anti plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_kanti", NULL);

  unlink(left_path);
  unlink(right_path);
}

static void q20_fixture(void) {
  char directory[128];
  snprintf(directory, sizeof directory, "/tmp/aigen_rel_q20_%ld",
           (long)getpid());
  mkdir(directory, 0700);
  char paths[5][200];
  const char *files[5] = {"nation", "supplier", "part", "partsupp",
                          "lineitem"};
  for (int index = 0; index < 5; ++index)
    snprintf(paths[index], sizeof paths[index], "%s/%s.tsv", directory,
             files[index]);
  write_file(paths[0], "0\tCANADA\n1\tIRAN\n");
  write_file(paths[1],
             "1\tSupplier#1\tAddr1\t0\n2\tSupplier#2\tAddr2\t1\n");
  write_file(paths[2], "1\tforest green\n2\tforest brown\n"
                       "3\twalnut forest\n");
  write_file(paths[3], "1\t1\t10\n1\t2\t50\n2\t1\t100\n3\t1\t100\n");
  write_file(paths[4],
             "1\t1\t1994-01-02\t10.00\n2\t1\t1994-12-31\t250.00\n"
             "2\t1\t1994-03-01\t10.00\n1\t1\t1995-01-01\t999.00\n");
  static aigen_rel_plan plan;
  char error[512] = "";
  expect(aigen_rel_q20_plan(&plan, directory, error, sizeof error),
         "q20 fixture plan finalize");
  char prefix[160];
  snprintf(prefix, sizeof prefix, "%s/q20", directory);
  check_plan_against_reference(&plan, prefix, "Supplier#1\tAddr1\n");
  for (int index = 0; index < 5; ++index)
    unlink(paths[index]);
  rmdir(directory);
}

static void q21_fixture(void) {
  char directory[128];
  snprintf(directory, sizeof directory, "/tmp/aigen_rel_q21_%ld",
           (long)getpid());
  mkdir(directory, 0700);
  char paths[4][200];
  const char *files[4] = {"nation", "supplier", "orders", "lineitem"};
  for (int index = 0; index < 4; ++index)
    snprintf(paths[index], sizeof paths[index], "%s/%s.tsv", directory,
             files[index]);
  write_file(paths[0], "0\tSAUDI ARABIA\n1\tFRANCE\n");
  write_file(paths[1],
             "1\tSupplier#1\t0\n2\tSupplier#2\t0\n3\tSupplier#3\t1\n");
  write_file(paths[2],
             "100\tF\n200\tO\n300\tF\n400\tF\n500\tF\n600\tF\n");
  write_file(paths[3],
             "100\t1\t1994-01-01\t1994-01-05\n"
             "100\t2\t1994-01-01\t1994-01-01\n"
             "200\t1\t1994-01-01\t1994-01-05\n"
             "200\t2\t1994-01-01\t1994-01-01\n"
             "300\t1\t1994-01-01\t1994-01-05\n"
             "300\t2\t1994-01-01\t1994-01-06\n"
             "400\t1\t1994-01-01\t1994-01-05\n"
             "500\t1\t1994-01-01\t1994-01-05\n"
             "500\t1\t1994-02-01\t1994-02-05\n"
             "500\t2\t1994-01-01\t1994-01-01\n"
             "600\t2\t1994-01-01\t1994-01-05\n"
             "600\t1\t1994-01-01\t1994-01-01\n");
  static aigen_rel_plan plan;
  char error[512] = "";
  expect(aigen_rel_q21_plan(&plan, directory, error, sizeof error),
         "q21 fixture plan finalize");
  char prefix[160];
  snprintf(prefix, sizeof prefix, "%s/q21", directory);
  check_plan_against_reference(&plan, prefix,
                               "Supplier#1\t3\nSupplier#2\t1\n");
  for (int index = 0; index < 4; ++index)
    unlink(paths[index]);
  rmdir(directory);
}

static void m3_features_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_m3_%ld.tsv",
           (long)getpid());
  write_file(path,
             "A\t100.00\t0.50\t1\t1994-01-02\n"
             "A\t50.00\t0.50\t0\t1994-01-03\n"
             "B\t200.00\t0.25\t1\t1995-01-01\n");
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, path, 5, 5);
  scan_col(&plan, 0, 0, "flag", AIGEN_REL_TYPE_STR, 0);
  scan_col(&plan, 0, 1, "amount", AIGEN_REL_TYPE_DEC2, 1);
  scan_col(&plan, 0, 2, "weight", AIGEN_REL_TYPE_DEC2, 2);
  scan_col(&plan, 0, 3, "ok", AIGEN_REL_TYPE_I32, 3);
  scan_col(&plan, 0, 4, "day", AIGEN_REL_TYPE_DATE, 4);
  uint32_t terms[2];
  terms[0] = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&plan, 4),
      aigen_rel_expr_const_i64(&plan, 8766));
  terms[1] = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_LT, aigen_rel_expr_column(&plan, 4),
      aigen_rel_expr_const_i64(&plan, 9131));
  uint32_t predicate = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_AND, terms[0], terms[1]);
  aigen_rel_node *filter = &plan.node[1];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate = predicate;
  aigen_rel_node *group = &plan.node[2];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 1;
  group->u.group.group_count = 1;
  group->u.group.group_key[0] = aigen_rel_expr_column(&plan, 0);
  group->u.group.aggregate_count = 5;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[1].expr = aigen_rel_expr_column(&plan, 1);
  group->u.group.aggregate[1].result_type = AIGEN_REL_TYPE_DEC2;
  group->u.group.aggregate[2].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[2].expr = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_MUL, aigen_rel_expr_column(&plan, 1),
      aigen_rel_expr_column(&plan, 2));
  group->u.group.aggregate[2].result_type = AIGEN_REL_TYPE_DEC4;
  uint32_t ok_expr = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_EQ, aigen_rel_expr_column(&plan, 3),
      aigen_rel_expr_const_i64(&plan, 1));
  group->u.group.aggregate[3].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[3].expr = ok_expr;
  uint32_t scaled6 = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_MUL, aigen_rel_expr_column(&plan, 1),
      aigen_rel_expr_const_i64(&plan, 10000));
  group->u.group.aggregate[4].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[4].expr = scaled6;
  group->u.group.aggregate[4].result_type = AIGEN_REL_TYPE_DEC6;
  aigen_rel_node *project = &plan.node[3];
  memset(project, 0, sizeof(*project));
  project->kind = AIGEN_REL_NODE_PROJECT;
  project->u.project.input = 2;
  project->u.project.count = 7;
  for (uint32_t column = 0; column < 6; ++column)
    project->u.project.expr[column] = aigen_rel_expr_column(&plan, column);
  project->u.project.expr[6] = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_DIV_F64, aigen_rel_expr_column(&plan, 2),
      aigen_rel_expr_column(&plan, 1));
  aigen_rel_node *topn = &plan.node[4];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 3;
  topn->u.topn.key_count = 1;
  topn->u.topn.key_column[0] = 0;
  topn->u.topn.limit = UINT32_MAX;
  plan.node_count = 5;
  plan.root = 4;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "m3 features plan finalize");
  if (error[0])
    fprintf(stderr, "m3 finalize error: %s\n", error);
  check_plan_against_reference(
      &plan, "/tmp/aigen_rel_m3out",
      "A\t2\t150.00\t75.0000\t1\t150.000000\t7500\n");
  unlink(path);
}

static void m3b2_features_fixture(void) {
  char directory[128];
  snprintf(directory, sizeof directory, "/tmp/aigen_rel_m3b2_%ld",
           (long)getpid());
  mkdir(directory, 0700);
  char left[200], right[200], left_out[200], right_out[200], join_out[200],
      group_out[200];
  snprintf(left, sizeof left, "%s/left.tsv", directory);
  snprintf(right, sizeof right, "%s/right.tsv", directory);
  snprintf(left_out, sizeof left_out, "%s/left_project.tsv", directory);
  snprintf(right_out, sizeof right_out, "%s/right_join.tsv", directory);
  snprintf(join_out, sizeof join_out, "%s/join.tsv", directory);
  snprintf(group_out, sizeof group_out, "%s/group.tsv", directory);
  write_file(left,
             "1\tPROMO-A\t1995-06-01\t100.00\n"
             "2\tOTHER\t1996-01-01\t50.00\n"
             "3\tPROMO-B\t1995-12-31\t25.00\n");
  write_file(right, "1\t10\n3\t30\n");

  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, left, 4, 4);
  scan_col(&plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "tag", AIGEN_REL_TYPE_STR, 1);
  scan_col(&plan, 0, 2, "day", AIGEN_REL_TYPE_DATE, 2);
  scan_col(&plan, 0, 3, "amount", AIGEN_REL_TYPE_DEC2, 3);
  uint32_t like = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_STR_LIKE, aigen_rel_expr_column(&plan, 1),
      aigen_rel_expr_const_str(&plan, "PROMO%", 6));
  uint32_t year = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_unary(&plan, AIGEN_REL_EXPR_DATE_YEAR,
                           aigen_rel_expr_column(&plan, 2)),
      aigen_rel_expr_const_i64(&plan, 1995));
  aigen_rel_node *filter = &plan.node[1];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate =
      aigen_rel_expr_binary(&plan, AIGEN_REL_EXPR_AND, like, year);
  aigen_rel_node *project = &plan.node[2];
  memset(project, 0, sizeof(*project));
  project->kind = AIGEN_REL_NODE_PROJECT;
  project->u.project.input = 1;
  project->u.project.count = 4;
  project->u.project.expr[0] =
      aigen_rel_expr_substr(&plan, aigen_rel_expr_column(&plan, 1), 0, 2);
  project->u.project.expr[1] = aigen_rel_expr_unary(
      &plan, AIGEN_REL_EXPR_DATE_YEAR, aigen_rel_expr_column(&plan, 2));
  project->u.project.expr[2] = aigen_rel_expr_column(&plan, 3);
  project->u.project.expr[3] = aigen_rel_expr_column(&plan, 0);
  aigen_rel_node *topn = &plan.node[3];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 2;
  topn->u.topn.key_count = 1;
  topn->u.topn.key_column[0] = 3;
  topn->u.topn.limit = UINT32_MAX;
  plan.node_count = 4;
  plan.root = 3;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "m3b2 feature plan finalize");
  if (error[0])
    fprintf(stderr, "m3b2 finalize error: %s\n", error);
  check_plan_against_reference(&plan, "/tmp/aigen_rel_m3b2_project",
                               "PR\t1995\t100.00\t1\n"
                               "PR\t1995\t25.00\t3\n");

  static aigen_rel_plan left_plan;
  memset(&left_plan, 0, sizeof left_plan);
  scan_table(&left_plan, 0, left, 4, 1);
  scan_col(&left_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_table(&left_plan, 1, right, 2, 2);
  scan_col(&left_plan, 1, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&left_plan, 1, 1, "val", AIGEN_REL_TYPE_I64, 1);
  aigen_rel_node *join = &left_plan.node[2];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_LEFT;
  join->u.join.left = 0;
  join->u.join.right = 1;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&left_plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&left_plan, 0);
  join->u.join.map_count = 2;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 0;
  join->u.join.out_side[1] = 1;
  join->u.join.out_column[1] = 1;
  left_plan.node_count = 3;
  left_plan.root = 2;
  expect(aigen_rel_finalize(&left_plan, error, sizeof error),
         "m3b2 left join finalize");
  check_plan_against_reference(&left_plan, "/tmp/aigen_rel_m3b2_left",
                               "1\t10\n2\t0\n3\t30\n");

  static aigen_rel_plan group_plan;
  memset(&group_plan, 0, sizeof group_plan);
  scan_table(&group_plan, 0, left, 4, 1);
  scan_col(&group_plan, 0, 0, "amount", AIGEN_REL_TYPE_DEC2, 3);
  aigen_rel_node *group = &group_plan.node[1];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 0;
  group->u.group.group_count = 1;
  group->u.group.group_key[0] = aigen_rel_expr_const_i64(&group_plan, 0);
  group->u.group.aggregate_count = 1;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[0].expr = aigen_rel_expr_column(&group_plan, 0);
  group->u.group.aggregate[0].name = "sum";
  group->u.group.aggregate[0].result_type = AIGEN_REL_TYPE_DEC2;
  group_plan.node_count = 2;
  group_plan.root = 1;
  expect(aigen_rel_finalize(&group_plan, error, sizeof error),
         "m3b2 const group finalize");
  check_plan_against_reference(&group_plan, "/tmp/aigen_rel_m3b2_group",
                               "0\t175.00\n");
  (void)left_out;
  (void)right_out;
  (void)join_out;
  (void)group_out;
  unlink(left);
  unlink(right);
  rmdir(directory);
}

static void selection_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_select_%ld.tsv",
           (long)getpid());
  write_file(path,
             "1\t10\t100\talpha\n2\t10\t200\tbeta\n"
             "3\t20\t150\talpine\n4\t30\t50\tgamma\n");
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, path, 4, 4);
  scan_col(&plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&plan, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  uint32_t grp = aigen_rel_expr_column(&plan, 1);
  uint32_t twenty = aigen_rel_expr_const_i64(&plan, 20);
  aigen_rel_node *filter = &plan.node[1];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate =
      aigen_rel_expr_binary(&plan, AIGEN_REL_EXPR_GE, grp, twenty);
  plan.node_count = 2;
  plan.root = 1;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize filter-root plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_select_root",
                               "3\t20\t150\talpine\n"
                               "4\t30\t50\tgamma\n");

  static aigen_rel_plan chained;
  memset(&chained, 0, sizeof chained);
  scan_table(&chained, 0, path, 4, 4);
  scan_col(&chained, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&chained, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&chained, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&chained, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  uint32_t grp2 = aigen_rel_expr_column(&chained, 1);
  uint32_t ten = aigen_rel_expr_const_i64(&chained, 10);
  uint32_t val = aigen_rel_expr_column(&chained, 2);
  uint32_t hundred = aigen_rel_expr_const_i64(&chained, 100);
  aigen_rel_node *first = &chained.node[1];
  memset(first, 0, sizeof(*first));
  first->kind = AIGEN_REL_NODE_FILTER;
  first->u.filter.input = 0;
  first->u.filter.predicate =
      aigen_rel_expr_binary(&chained, AIGEN_REL_EXPR_GE, grp2, ten);
  aigen_rel_node *second = &chained.node[2];
  memset(second, 0, sizeof(*second));
  second->kind = AIGEN_REL_NODE_FILTER;
  second->u.filter.input = 1;
  second->u.filter.predicate =
      aigen_rel_expr_binary(&chained, AIGEN_REL_EXPR_GE, val, hundred);
  aigen_rel_node *topn = &chained.node[3];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 2;
  topn->u.topn.key_count = 1;
  topn->u.topn.key_column[0] = 2;
  topn->u.topn.descending[0] = 1;
  topn->u.topn.limit = 2;
  chained.node_count = 4;
  chained.root = 3;
  expect(aigen_rel_finalize(&chained, error, sizeof error),
         "finalize chained selection plan");
  check_plan_against_reference(&chained, "/tmp/aigen_rel_select_chain",
                               "2\t10\t200\tbeta\n"
                               "3\t20\t150\talpine\n");
  unlink(path);
}

static void sorted_group_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_sorted_%ld.tsv",
           (long)getpid());
  write_file(path,
             "10\t1\n10\t2\n10\t3\n20\t4\n20\t5\n30\t6\n");
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, path, 2, 2);
  scan_col(&plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "val", AIGEN_REL_TYPE_I64, 1);
  aigen_rel_node *group = &plan.node[1];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 0;
  group->u.group.group_count = 1;
  group->u.group.group_key[0] = aigen_rel_expr_column(&plan, 0);
  group->u.group.aggregate_count = 4;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[1].expr = aigen_rel_expr_column(&plan, 1);
  group->u.group.aggregate[2].kind = AIGEN_REL_AGG_MIN;
  group->u.group.aggregate[2].expr = aigen_rel_expr_column(&plan, 1);
  group->u.group.aggregate[3].kind = AIGEN_REL_AGG_MAX;
  group->u.group.aggregate[3].expr = aigen_rel_expr_column(&plan, 1);
  plan.node_count = 2;
  plan.root = 1;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize sorted group plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_sorted_group",
                               "10\t3\t6\t1\t3\n"
                               "20\t2\t9\t4\t5\n"
                               "30\t1\t6\t6\t6\n");

  static aigen_rel_plan filtered;
  memset(&filtered, 0, sizeof filtered);
  scan_table(&filtered, 0, path, 2, 2);
  scan_col(&filtered, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&filtered, 0, 1, "val", AIGEN_REL_TYPE_I64, 1);
  uint32_t val = aigen_rel_expr_column(&filtered, 1);
  uint32_t three = aigen_rel_expr_const_i64(&filtered, 3);
  aigen_rel_node *filter = &filtered.node[1];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate =
      aigen_rel_expr_binary(&filtered, AIGEN_REL_EXPR_GE, val, three);
  aigen_rel_node *filtered_group = &filtered.node[2];
  memset(filtered_group, 0, sizeof(*filtered_group));
  filtered_group->kind = AIGEN_REL_NODE_GROUP;
  filtered_group->u.group.input = 1;
  filtered_group->u.group.group_count = 1;
  filtered_group->u.group.group_key[0] = aigen_rel_expr_column(&filtered, 0);
  filtered_group->u.group.aggregate_count = 4;
  filtered_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  filtered_group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  filtered_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  filtered_group->u.group.aggregate[1].expr = aigen_rel_expr_column(&filtered, 1);
  filtered_group->u.group.aggregate[2].kind = AIGEN_REL_AGG_MIN;
  filtered_group->u.group.aggregate[2].expr = aigen_rel_expr_column(&filtered, 1);
  filtered_group->u.group.aggregate[3].kind = AIGEN_REL_AGG_MAX;
  filtered_group->u.group.aggregate[3].expr = aigen_rel_expr_column(&filtered, 1);
  filtered.node_count = 3;
  filtered.root = 2;
  expect(aigen_rel_finalize(&filtered, error, sizeof error),
         "finalize filtered sorted group plan");
  check_plan_against_reference(&filtered, "/tmp/aigen_rel_sorted_filtered",
                               "10\t1\t3\t3\t3\n"
                               "20\t2\t9\t4\t5\n"
                               "30\t1\t6\t6\t6\n");
  expect(aigen_rel_key_equal("a", 1, "a", 1) == 1, "key equal length one");
  expect(aigen_rel_key_equal("a", 1, "b", 1) == 0, "key unequal length one");
  expect(aigen_rel_key_equal("ab", 2, "ab", 2) == 1, "key equal short");
  expect(aigen_rel_key_equal("ab", 2, "ab", 3) == 0, "key unequal length");
  expect(aigen_rel_key_equal("Brand#23", 8, "Brand#23", 8) == 1,
         "key equal eight");
  expect(aigen_rel_key_equal("MEDIUM POLISHED", 15, "MEDIUM POLISHED", 15) == 1,
         "key equal sixteen range");
  expect(aigen_rel_key_equal("MEDIUM POLISHED", 15, "MEDIUM POLISHED", 14) == 0,
         "key unequal sixteen range");
  expect(aigen_rel_key_equal("longer string value", 19, "longer string value",
                             19) == 1,
         "key equal long");
  expect(aigen_rel_key_equal("longer string value", 19, "longer string valuf",
                             19) == 0,
         "key unequal long");
  unlink(path);
}

static void probe_direct_join_fixture(void) {
  char right_path[128], left_path[128], high_path[128];
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_dj_right_%ld.tsv",
           (long)getpid());
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_dj_left_%ld.tsv",
           (long)getpid());
  snprintf(high_path, sizeof high_path, "/tmp/aigen_rel_dj_high_%ld.tsv",
           (long)getpid());
  FILE *right_file = fopen(right_path, "wb");
  expect(right_file != NULL, "open direct join right fixture");
  if (right_file != NULL) {
    for (uint32_t row = 0; row < 4096; ++row)
      fprintf(right_file, "%u\t%u\t%u\n", (row * 3u) % 4096u, row * 3u,
              row % 7u);
    expect(fclose(right_file) == 0, "close direct join right fixture");
  }
  FILE *left_file = fopen(left_path, "wb");
  expect(left_file != NULL, "open direct join left fixture");
  if (left_file != NULL) {
    for (uint32_t row = 0; row < 16384; ++row) {
      uint32_t key = row < 2048 ? 8192u + row : (row - 2048u) % 4096u;
      fprintf(left_file, "%u\t%u\t%u\n", key, row, row % 5u);
    }
    expect(fclose(left_file) == 0, "close direct join left fixture");
  }
  FILE *high_file = fopen(high_path, "wb");
  expect(high_file != NULL, "open direct join high-match fixture");
  if (high_file != NULL) {
    for (uint32_t row = 0; row < 16384; ++row)
      fprintf(high_file, "%u\t%u\t%u\n", row % 4096u, row, row % 5u);
    expect(fclose(high_file) == 0, "close direct join high-match fixture");
  }

  char error[512] = "";
  char release_error[256] = "";
  aigen_rel_result actual;
  aigen_rel_profile profile;
  aigen_rel_lane *lane = NULL;

  static aigen_rel_plan chain;
  memset(&chain, 0, sizeof chain);
  scan_table(&chain, 0, right_path, 3, 3);
  scan_col(&chain, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&chain, 0, 1, "cost", AIGEN_REL_TYPE_I32, 1);
  scan_col(&chain, 0, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  scan_table(&chain, 1, left_path, 3, 3);
  scan_col(&chain, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&chain, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_col(&chain, 1, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *chain_filter = &chain.node[2];
  memset(chain_filter, 0, sizeof(*chain_filter));
  chain_filter->kind = AIGEN_REL_NODE_FILTER;
  chain_filter->u.filter.input = 1;
  chain_filter->u.filter.predicate = aigen_rel_expr_binary(
      &chain, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&chain, 1),
      aigen_rel_expr_const_i64(&chain, 0));
  aigen_rel_node *chain_join = &chain.node[3];
  memset(chain_join, 0, sizeof(*chain_join));
  chain_join->kind = AIGEN_REL_NODE_JOIN;
  chain_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  chain_join->u.join.left = 2;
  chain_join->u.join.right = 0;
  chain_join->u.join.key_count = 1;
  chain_join->u.join.left_key[0] = aigen_rel_expr_column(&chain, 0);
  chain_join->u.join.right_key[0] = aigen_rel_expr_column(&chain, 0);
  chain_join->u.join.map_count = 2;
  chain_join->u.join.out_side[0] = 0;
  chain_join->u.join.out_column[0] = 1;
  chain_join->u.join.out_side[1] = 1;
  chain_join->u.join.out_column[1] = 1;
  chain.node_count = 4;
  chain.root = 3;
  expect(aigen_rel_finalize(&chain, error, sizeof error),
         "finalize chain direct probe join plan");
  check_plan_against_reference(&chain, "/tmp/aigen_rel_dj_chain", NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&chain, 1, &lane, error, sizeof error),
         "prepare chain direct probe join lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &chain, &actual, &profile, error,
                                    sizeof error),
         "run chain direct probe join profile");
  expect(actual.table != NULL && actual.table->rows == 14336 &&
             profile.node[3].join_domain == 1 &&
             profile.node[3].join_host_probe == 0 &&
             profile.node[3].fused == 1,
         "chain direct probe join uses bounded domain");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release chain direct probe join lane");

  static aigen_rel_plan high;
  memset(&high, 0, sizeof high);
  scan_table(&high, 0, right_path, 3, 3);
  scan_col(&high, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&high, 0, 1, "cost", AIGEN_REL_TYPE_I32, 1);
  scan_col(&high, 0, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  scan_table(&high, 1, high_path, 3, 3);
  scan_col(&high, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&high, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_col(&high, 1, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *high_filter = &high.node[2];
  memset(high_filter, 0, sizeof(*high_filter));
  high_filter->kind = AIGEN_REL_NODE_FILTER;
  high_filter->u.filter.input = 1;
  high_filter->u.filter.predicate = aigen_rel_expr_binary(
      &high, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&high, 1),
      aigen_rel_expr_const_i64(&high, 0));
  aigen_rel_node *high_join = &high.node[3];
  memset(high_join, 0, sizeof(*high_join));
  high_join->kind = AIGEN_REL_NODE_JOIN;
  high_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  high_join->u.join.left = 2;
  high_join->u.join.right = 0;
  high_join->u.join.key_count = 1;
  high_join->u.join.left_key[0] = aigen_rel_expr_column(&high, 0);
  high_join->u.join.right_key[0] = aigen_rel_expr_column(&high, 0);
  high_join->u.join.map_count = 2;
  high_join->u.join.out_side[0] = 0;
  high_join->u.join.out_column[0] = 1;
  high_join->u.join.out_side[1] = 1;
  high_join->u.join.out_column[1] = 1;
  high.node_count = 4;
  high.root = 3;
  expect(aigen_rel_finalize(&high, error, sizeof error),
         "finalize high-match direct probe fallback plan");
  check_plan_against_reference(&high, "/tmp/aigen_rel_dj_high", NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&high, 1, &lane, error, sizeof error),
         "prepare high-match direct probe fallback lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &high, &actual, &profile, error,
                                    sizeof error),
         "run high-match direct probe fallback profile");
  expect(actual.table != NULL && actual.table->rows == 16384 &&
             profile.node[3].join_domain == 0,
         "dense probe sample stays on the hash join path");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release high-match direct probe fallback lane");

  static aigen_rel_plan normal;
  memset(&normal, 0, sizeof normal);
  scan_table(&normal, 0, right_path, 3, 3);
  scan_col(&normal, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&normal, 0, 1, "cost", AIGEN_REL_TYPE_I32, 1);
  scan_col(&normal, 0, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  scan_table(&normal, 1, left_path, 3, 3);
  scan_col(&normal, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&normal, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_col(&normal, 1, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *normal_extra = &normal.node[2];
  memset(normal_extra, 0, sizeof(*normal_extra));
  normal_extra->kind = AIGEN_REL_NODE_FILTER;
  normal_extra->u.filter.input = 1;
  normal_extra->u.filter.predicate = aigen_rel_expr_binary(
      &normal, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&normal, 1),
      aigen_rel_expr_const_i64(&normal, 0));
  aigen_rel_node *normal_filter = &normal.node[3];
  memset(normal_filter, 0, sizeof(*normal_filter));
  normal_filter->kind = AIGEN_REL_NODE_FILTER;
  normal_filter->u.filter.input = 1;
  normal_filter->u.filter.predicate = aigen_rel_expr_binary(
      &normal, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&normal, 1),
      aigen_rel_expr_const_i64(&normal, 0));
  aigen_rel_node *normal_join = &normal.node[4];
  memset(normal_join, 0, sizeof(*normal_join));
  normal_join->kind = AIGEN_REL_NODE_JOIN;
  normal_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  normal_join->u.join.left = 3;
  normal_join->u.join.right = 0;
  normal_join->u.join.key_count = 1;
  normal_join->u.join.left_key[0] = aigen_rel_expr_column(&normal, 0);
  normal_join->u.join.right_key[0] = aigen_rel_expr_column(&normal, 0);
  normal_join->u.join.map_count = 2;
  normal_join->u.join.out_side[0] = 0;
  normal_join->u.join.out_column[0] = 1;
  normal_join->u.join.out_side[1] = 1;
  normal_join->u.join.out_column[1] = 1;
  normal.node_count = 5;
  normal.root = 4;
  expect(aigen_rel_finalize(&normal, error, sizeof error),
         "finalize normal direct probe join plan");
  check_plan_against_reference(&normal, "/tmp/aigen_rel_dj_normal", NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&normal, 1, &lane, error, sizeof error),
         "prepare normal direct probe join lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &normal, &actual, &profile, error,
                                    sizeof error),
         "run normal direct probe join profile");
  expect(actual.table != NULL && actual.table->rows == 14336 &&
             profile.node[4].join_domain == 1 &&
             profile.node[4].join_host_probe == 0 &&
             profile.node[4].fused == 0,
         "normal direct probe join uses bounded domain");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release normal direct probe join lane");
  unlink(right_path);
  unlink(left_path);
  unlink(high_path);
}

static void sorted_merge_left4_fixture(void) {
  char right_path[128], left_path[128];
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_sm4_right_%ld.tsv",
           (long)getpid());
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_sm4_left_%ld.tsv",
           (long)getpid());
  FILE *right_file = fopen(right_path, "wb");
  expect(right_file != NULL, "open sorted merge left4 right fixture");
  if (right_file != NULL) {
    for (uint32_t row = 0; row < 4096; ++row)
      fprintf(right_file, "%u\t%u\t%u\t%u\n", row, row + 1u, row + 2u,
              row + 3u);
    expect(fclose(right_file) == 0, "close sorted merge left4 right fixture");
  }
  FILE *left_file = fopen(left_path, "wb");
  expect(left_file != NULL, "open sorted merge left4 left fixture");
  if (left_file != NULL) {
    for (uint32_t row = 0; row < 16384; ++row)
      fprintf(left_file, "%u\t%u\t%u\t%u\n", row / 4u, row, row % 5u,
              row % 7u);
    expect(fclose(left_file) == 0, "close sorted merge left4 left fixture");
  }

  char error[512] = "", release_error[256] = "";
  aigen_rel_result actual;
  aigen_rel_profile profile;
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, right_path, 4, 4);
  for (uint32_t column = 0; column < 4; ++column)
    scan_col(&plan, 0, column, "right", AIGEN_REL_TYPE_I32, column);
  scan_table(&plan, 1, left_path, 4, 4);
  for (uint32_t column = 0; column < 4; ++column)
    scan_col(&plan, 1, column, "left", AIGEN_REL_TYPE_I32, column);
  aigen_rel_node *filter = &plan.node[2];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 1;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&plan, 0),
      aigen_rel_expr_const_i64(&plan, 0));
  aigen_rel_node *join = &plan.node[3];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_INNER;
  join->u.join.left = 2;
  join->u.join.right = 0;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.map_count = 4;
  for (uint32_t column = 0; column < 4; ++column) {
    join->u.join.out_side[column] = 0;
    join->u.join.out_column[column] = (uint16_t)column;
  }
  plan.node_count = 4;
  plan.root = 3;
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize sorted merge left4 plan");
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare sorted merge left4 lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run sorted merge left4 profile");
  expect(actual.table != NULL && actual.table->rows == 16384 &&
             profile.node[3].join_sorted_merge == 1 &&
             profile.node[3].fused == 1,
         "sorted merge left4 streams matched rows");
  if (actual.table != NULL && actual.table->rows == 16384) {
    const int32_t *first = actual.table->data[0];
    const int32_t *last = actual.table->data[3];
    expect(first[0] == 0 && first[1] == 0 && first[16383] == 4095 &&
               last[0] == 0 && last[16383] == 3,
           "sorted merge left4 copies left columns");
  }
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release sorted merge left4 lane");
  unlink(right_path);
  unlink(left_path);
}

static void sorted_merge_mixed5_fixture(void) {
  char right_path[128], left_path[128];
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_sm5_right_%ld.tsv",
           (long)getpid());
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_sm5_left_%ld.tsv",
           (long)getpid());
  FILE *right_file = fopen(right_path, "wb");
  expect(right_file != NULL, "open sorted merge mixed5 right fixture");
  if (right_file != NULL) {
    for (uint32_t row = 0; row < 4096; ++row)
      fprintf(right_file, "%u\t%u\n", row, row + 7u);
    expect(fclose(right_file) == 0, "close sorted merge mixed5 right fixture");
  }
  FILE *left_file = fopen(left_path, "wb");
  expect(left_file != NULL, "open sorted merge mixed5 left fixture");
  if (left_file != NULL) {
    for (uint32_t row = 0; row < 16384; ++row)
      fprintf(left_file, "%u\t%u\t%u.25\t%u.50\t1995-01-%02u\n", row / 4u,
              row, row % 97u, row % 89u, 1u + row % 28u);
    expect(fclose(left_file) == 0, "close sorted merge mixed5 left fixture");
  }

  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, right_path, 2, 2);
  scan_col(&plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "r", AIGEN_REL_TYPE_I32, 1);
  scan_table(&plan, 1, left_path, 5, 5);
  scan_col(&plan, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 1, 1, "a", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 1, 2, "b", AIGEN_REL_TYPE_DEC2, 2);
  scan_col(&plan, 1, 3, "c", AIGEN_REL_TYPE_DEC2, 3);
  scan_col(&plan, 1, 4, "d", AIGEN_REL_TYPE_DATE, 4);
  aigen_rel_node *filter = &plan.node[2];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 1;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&plan, 0),
      aigen_rel_expr_const_i64(&plan, 0));
  aigen_rel_node *join = &plan.node[3];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_INNER;
  join->u.join.left = 2;
  join->u.join.right = 0;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.map_count = 5;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 1;
  join->u.join.out_side[1] = 0;
  join->u.join.out_column[1] = 2;
  join->u.join.out_side[2] = 0;
  join->u.join.out_column[2] = 3;
  join->u.join.out_side[3] = 0;
  join->u.join.out_column[3] = 4;
  join->u.join.out_side[4] = 1;
  join->u.join.out_column[4] = 1;
  plan.node_count = 4;
  plan.root = 3;
  char error[512] = "", release_error[256] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize sorted merge mixed5 plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_sm5", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare sorted merge mixed5 lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run sorted merge mixed5 profile");
  expect(actual.table != NULL && actual.table->rows == 16384 &&
             profile.node[3].join_sorted_merge == 1 &&
             profile.node[3].fused == 1,
         "sorted merge mixed5 streams matched rows");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release sorted merge mixed5 lane");
  unlink(right_path);
  unlink(left_path);
}

static void group_count_cache_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_gc_%ld.tsv", (long)getpid());
  FILE *file = fopen(path, "wb");
  expect(file != NULL, "open group count cache fixture");
  if (file != NULL) {
    for (uint32_t group = 0; group < 1200; ++group)
      fprintf(file, "B%04u\tTYPE_%04u_ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789\t%u\n",
              group, group, group % 7u);
    for (uint32_t pass = 0; pass < 2; ++pass)
      for (uint32_t group = 0; group < 1200; ++group) {
        if (group % 3u == 0)
          fprintf(file,
                  "B%04u\tTYPE_%04u_ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789\t%u\n",
                  group, group, group % 7u);
        else
          fprintf(file, "B%04u\tT%04u_ABCDEFGH\t%u\n", group, group,
                  group % 7u);
      }
    expect(fclose(file) == 0, "close group count cache fixture");
  }
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, path, 3, 3);
  scan_col(&plan, 0, 0, "brand", AIGEN_REL_TYPE_STR, 0);
  scan_col(&plan, 0, 1, "type", AIGEN_REL_TYPE_STR, 1);
  scan_col(&plan, 0, 2, "size", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *group = &plan.node[1];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 0;
  group->u.group.group_count = 3;
  group->u.group.group_key[0] = aigen_rel_expr_column(&plan, 0);
  group->u.group.group_key[1] = aigen_rel_expr_column(&plan, 1);
  group->u.group.group_key[2] = aigen_rel_expr_column(&plan, 2);
  group->u.group.aggregate_count = 1;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  group->u.group.aggregate[0].name = "cnt";
  plan.node_count = 2;
  plan.root = 1;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize group count cache plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_gc", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare group count cache lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run group count cache lane");
  expect(actual.table != NULL && actual.table->rows == 2000,
         "group count cache keeps grouped rows");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release group count cache lane");
  unlink(path);
}

static void sorted_merge_left3_fixture(void) {
  char right_path[128], left_path[128];
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_sm3_right_%ld.tsv",
           (long)getpid());
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_sm3_left_%ld.tsv",
           (long)getpid());
  FILE *right_file = fopen(right_path, "wb");
  expect(right_file != NULL, "open sorted merge left3 right fixture");
  if (right_file != NULL) {
    for (uint32_t row = 0; row < 4096; ++row)
      fprintf(right_file, "%u\n", row);
    expect(fclose(right_file) == 0, "close sorted merge left3 right fixture");
  }
  FILE *left_file = fopen(left_path, "wb");
  expect(left_file != NULL, "open sorted merge left3 left fixture");
  if (left_file != NULL) {
    for (uint32_t row = 0; row < 16384; ++row)
      fprintf(left_file, "%u\t%u\t%u\t%u.25\n", row / 4u, row, row % 7u,
              row % 97u);
    expect(fclose(left_file) == 0, "close sorted merge left3 left fixture");
  }
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, right_path, 1, 1);
  scan_col(&plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_table(&plan, 1, left_path, 4, 4);
  scan_col(&plan, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 1, 1, "a", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 1, 2, "b", AIGEN_REL_TYPE_I32, 2);
  scan_col(&plan, 1, 3, "c", AIGEN_REL_TYPE_DEC2, 3);
  aigen_rel_node *filter = &plan.node[2];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 1;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&plan, 0),
      aigen_rel_expr_const_i64(&plan, 0));
  aigen_rel_node *join = &plan.node[3];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_INNER;
  join->u.join.left = 2;
  join->u.join.right = 0;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.map_count = 3;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 1;
  join->u.join.out_side[1] = 0;
  join->u.join.out_column[1] = 2;
  join->u.join.out_side[2] = 0;
  join->u.join.out_column[2] = 3;
  plan.node_count = 4;
  plan.root = 3;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize sorted merge left3 plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_sm3", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare sorted merge left3 lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run sorted merge left3 profile");
  expect(actual.table != NULL && actual.table->rows == 16384 &&
             profile.node[3].join_sorted_merge == 1 &&
             profile.node[3].fused == 1,
         "sorted merge left3 streams matched rows");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release sorted merge left3 lane");
  unlink(right_path);
  unlink(left_path);
}

static void sorted_merge_join_fixture(void) {
  char right_path[128], left_path[128], unordered_path[128];
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_sm_right_%ld.tsv",
           (long)getpid());
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_sm_left_%ld.tsv",
           (long)getpid());
  snprintf(unordered_path, sizeof unordered_path,
           "/tmp/aigen_rel_sm_unordered_%ld.tsv", (long)getpid());
  FILE *right_file = fopen(right_path, "wb");
  expect(right_file != NULL, "open sorted merge right fixture");
  if (right_file != NULL) {
    for (uint32_t row = 0; row < 4096; ++row)
      fprintf(right_file, "%u\t%u\t%u\n", row, row * 3u, row % 7u);
    expect(fclose(right_file) == 0, "close sorted merge right fixture");
  }
  FILE *left_file = fopen(left_path, "wb");
  expect(left_file != NULL, "open sorted merge left fixture");
  if (left_file != NULL) {
    for (uint32_t row = 0; row < 16384; ++row)
      fprintf(left_file, "%u\t%u\t%u\n", row / 4u, row, row % 5u);
    expect(fclose(left_file) == 0, "close sorted merge left fixture");
  }
  FILE *unordered_file = fopen(unordered_path, "wb");
  expect(unordered_file != NULL, "open sorted merge unordered fixture");
  if (unordered_file != NULL) {
    for (uint32_t row = 0; row < 16384; ++row) {
      uint32_t key = row < 2048u ? row : 4095u - ((row - 2048u) % 4096u);
      fprintf(unordered_file, "%u\t%u\t%u\n", key, row, row % 5u);
    }
    expect(fclose(unordered_file) == 0, "close sorted merge unordered fixture");
  }

  char error[512] = "";
  char release_error[256] = "";
  aigen_rel_result actual;
  aigen_rel_profile profile;
  aigen_rel_lane *lane = NULL;

  static aigen_rel_plan chain;
  memset(&chain, 0, sizeof chain);
  scan_table(&chain, 0, right_path, 3, 3);
  scan_col(&chain, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&chain, 0, 1, "cost", AIGEN_REL_TYPE_I32, 1);
  scan_col(&chain, 0, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  scan_table(&chain, 1, left_path, 3, 3);
  scan_col(&chain, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&chain, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_col(&chain, 1, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *chain_filter = &chain.node[2];
  memset(chain_filter, 0, sizeof(*chain_filter));
  chain_filter->kind = AIGEN_REL_NODE_FILTER;
  chain_filter->u.filter.input = 1;
  chain_filter->u.filter.predicate = aigen_rel_expr_binary(
      &chain, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&chain, 1),
      aigen_rel_expr_const_i64(&chain, 0));
  aigen_rel_node *chain_join = &chain.node[3];
  memset(chain_join, 0, sizeof(*chain_join));
  chain_join->kind = AIGEN_REL_NODE_JOIN;
  chain_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  chain_join->u.join.left = 2;
  chain_join->u.join.right = 0;
  chain_join->u.join.key_count = 1;
  chain_join->u.join.left_key[0] = aigen_rel_expr_column(&chain, 0);
  chain_join->u.join.right_key[0] = aigen_rel_expr_column(&chain, 0);
  chain_join->u.join.map_count = 2;
  chain_join->u.join.out_side[0] = 0;
  chain_join->u.join.out_column[0] = 1;
  chain_join->u.join.out_side[1] = 1;
  chain_join->u.join.out_column[1] = 1;
  chain.node_count = 4;
  chain.root = 3;
  expect(aigen_rel_finalize(&chain, error, sizeof error),
         "finalize sorted merge chain plan");
  check_plan_against_reference(&chain, "/tmp/aigen_rel_sm_chain", NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&chain, 1, &lane, error, sizeof error),
         "prepare sorted merge chain lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &chain, &actual, &profile, error,
                                    sizeof error),
         "run sorted merge chain profile");
  expect(actual.table != NULL && actual.table->rows == 16384 &&
             profile.node[3].join_sorted_merge == 1 &&
             profile.node[3].join_domain == 0 &&
             profile.node[3].join_host_probe == 0 &&
             profile.node[3].fused == 1,
         "chain sorted merge streams unique build keys");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release sorted merge chain lane");

  static aigen_rel_plan unordered;
  memset(&unordered, 0, sizeof unordered);
  scan_table(&unordered, 0, right_path, 3, 3);
  scan_col(&unordered, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&unordered, 0, 1, "cost", AIGEN_REL_TYPE_I32, 1);
  scan_col(&unordered, 0, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  scan_table(&unordered, 1, unordered_path, 3, 3);
  scan_col(&unordered, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&unordered, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_col(&unordered, 1, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *unordered_filter = &unordered.node[2];
  memset(unordered_filter, 0, sizeof(*unordered_filter));
  unordered_filter->kind = AIGEN_REL_NODE_FILTER;
  unordered_filter->u.filter.input = 1;
  unordered_filter->u.filter.predicate = aigen_rel_expr_binary(
      &unordered, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&unordered, 1),
      aigen_rel_expr_const_i64(&unordered, 0));
  aigen_rel_node *unordered_join = &unordered.node[3];
  memset(unordered_join, 0, sizeof(*unordered_join));
  unordered_join->kind = AIGEN_REL_NODE_JOIN;
  unordered_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  unordered_join->u.join.left = 2;
  unordered_join->u.join.right = 0;
  unordered_join->u.join.key_count = 1;
  unordered_join->u.join.left_key[0] = aigen_rel_expr_column(&unordered, 0);
  unordered_join->u.join.right_key[0] = aigen_rel_expr_column(&unordered, 0);
  unordered_join->u.join.map_count = 2;
  unordered_join->u.join.out_side[0] = 0;
  unordered_join->u.join.out_column[0] = 1;
  unordered_join->u.join.out_side[1] = 1;
  unordered_join->u.join.out_column[1] = 1;
  unordered.node_count = 4;
  unordered.root = 3;
  expect(aigen_rel_finalize(&unordered, error, sizeof error),
         "finalize sorted merge fallback plan");
  check_plan_against_reference(&unordered, "/tmp/aigen_rel_sm_unordered", NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&unordered, 1, &lane, error, sizeof error),
         "prepare sorted merge fallback lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &unordered, &actual, &profile, error,
                                    sizeof error),
         "run sorted merge fallback profile");
  expect(actual.table != NULL && actual.table->rows == 16384 &&
             profile.node[3].join_sorted_merge == 0,
         "mid-stream sorted violation falls back exact");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release sorted merge fallback lane");

  static aigen_rel_plan normal;
  memset(&normal, 0, sizeof normal);
  scan_table(&normal, 0, right_path, 3, 3);
  scan_col(&normal, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&normal, 0, 1, "cost", AIGEN_REL_TYPE_I32, 1);
  scan_col(&normal, 0, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  scan_table(&normal, 1, left_path, 3, 3);
  scan_col(&normal, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&normal, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_col(&normal, 1, 2, "extra", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *normal_extra = &normal.node[2];
  memset(normal_extra, 0, sizeof(*normal_extra));
  normal_extra->kind = AIGEN_REL_NODE_FILTER;
  normal_extra->u.filter.input = 1;
  normal_extra->u.filter.predicate = aigen_rel_expr_binary(
      &normal, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&normal, 1),
      aigen_rel_expr_const_i64(&normal, 0));
  aigen_rel_node *normal_filter = &normal.node[3];
  memset(normal_filter, 0, sizeof(*normal_filter));
  normal_filter->kind = AIGEN_REL_NODE_FILTER;
  normal_filter->u.filter.input = 1;
  normal_filter->u.filter.predicate = aigen_rel_expr_binary(
      &normal, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&normal, 1),
      aigen_rel_expr_const_i64(&normal, 0));
  aigen_rel_node *normal_join = &normal.node[4];
  memset(normal_join, 0, sizeof(*normal_join));
  normal_join->kind = AIGEN_REL_NODE_JOIN;
  normal_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  normal_join->u.join.left = 3;
  normal_join->u.join.right = 0;
  normal_join->u.join.key_count = 1;
  normal_join->u.join.left_key[0] = aigen_rel_expr_column(&normal, 0);
  normal_join->u.join.right_key[0] = aigen_rel_expr_column(&normal, 0);
  normal_join->u.join.map_count = 2;
  normal_join->u.join.out_side[0] = 0;
  normal_join->u.join.out_column[0] = 1;
  normal_join->u.join.out_side[1] = 1;
  normal_join->u.join.out_column[1] = 1;
  normal.node_count = 5;
  normal.root = 4;
  expect(aigen_rel_finalize(&normal, error, sizeof error),
         "finalize normal sorted merge plan");
  check_plan_against_reference(&normal, "/tmp/aigen_rel_sm_normal", NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&normal, 1, &lane, error, sizeof error),
         "prepare normal sorted merge lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &normal, &actual, &profile, error,
                                    sizeof error),
         "run normal sorted merge profile");
  expect(actual.table != NULL && actual.table->rows == 16384 &&
             profile.node[4].join_sorted_merge == 1 &&
             profile.node[4].fused == 0,
         "normal sorted merge streams unique build keys");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release normal sorted merge lane");
  unlink(right_path);
  unlink(left_path);
  unlink(unordered_path);
}

static void scan_filter_fusion_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_fusion_%ld.tsv",
           (long)getpid());
  FILE *file = fopen(path, "wb");
  expect(file != NULL, "open fusion fixture");
  if (file != NULL) {
    for (uint32_t row = 0; row < 3000; ++row) {
      fprintf(file, "%u\t%u\trow%04u\t%u.%02u\n", row, row % 10u, row,
              row, row % 100u);
    }
    expect(fclose(file) == 0, "close fusion fixture");
  }
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, path, 4, 4);
  scan_col(&plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 0, 2, "name", AIGEN_REL_TYPE_STR, 2);
  scan_col(&plan, 0, 3, "amount", AIGEN_REL_TYPE_DEC2, 3);
  uint32_t grp = aigen_rel_expr_column(&plan, 1);
  uint32_t two = aigen_rel_expr_const_i64(&plan, 2);
  aigen_rel_node *filter = &plan.node[1];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate =
      aigen_rel_expr_binary(&plan, AIGEN_REL_EXPR_LT, grp, two);
  plan.node_count = 2;
  plan.root = 1;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize scan/filter fusion plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_fusion", NULL);

  aigen_rel_result reference;
  expect(aigen_rel_run_reference(&plan, &reference, error, sizeof error),
         "fusion reference run");
  uint64_t digest = reference.table ? aigen_rel_digest(reference.table) : 0;
  uint64_t rows = reference.table ? reference.table->rows : 0;
  expect(rows == 600, "fusion reference rows");
  aigen_rel_result_free(&reference);

  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare fusion profile lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run fusion profile lane");
  expect(actual.table != NULL && actual.table->rows == rows &&
             aigen_rel_digest(actual.table) == digest,
         "fusion profile digest");
  if (actual.table != NULL) {
    const uint64_t *selection = actual.table->selection;
    expect(selection != NULL, "fusion identity selection present");
    if (selection != NULL) {
      int identity = 1;
      for (uint64_t row = 0; row < rows; ++row)
        if (selection[row] != row)
          identity = 0;
      expect(identity, "fusion identity selection maps dense rows");
    }
  }
  expect(profile.node[0].kind == AIGEN_REL_NODE_SCAN &&
             profile.node[0].output_rows == 3000 &&
             profile.node[0].mode == 1,
         "fusion scan profile");
  expect(profile.node[0].lazy == 1 &&
             profile.node[0].lazy_columns == 2 &&
             profile.node[0].lazy_rows > 0,
         "fusion scan lazy payload profile");
  expect(profile.node[1].kind == AIGEN_REL_NODE_FILTER &&
             profile.node[1].input_rows == 3000 &&
             profile.node[1].output_rows == 600 &&
             profile.node[1].mode == AIGEN_REL_FILTER_MODE_FUSED &&
             profile.node[1].selected_output == 1,
         "fusion filter profile");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release fusion lane");

  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, path, 4, 4);
  scan_col(&plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 0, 2, "name", AIGEN_REL_TYPE_STR, 2);
  scan_col(&plan, 0, 3, "amount", AIGEN_REL_TYPE_DEC2, 3);
  grp = aigen_rel_expr_column(&plan, 1);
  uint32_t one = aigen_rel_expr_const_i64(&plan, 1);
  filter = &plan.node[1];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate =
      aigen_rel_expr_binary(&plan, AIGEN_REL_EXPR_LT, grp, one);
  plan.node_count = 2;
  plan.root = 1;
  error[0] = '\0';
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize compact lazy fusion plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_fusion_compact", NULL);
  expect(aigen_rel_run_reference(&plan, &reference, error, sizeof error),
         "compact lazy reference run");
  digest = reference.table ? aigen_rel_digest(reference.table) : 0;
  rows = reference.table ? reference.table->rows : 0;
  expect(rows == 300, "compact lazy reference rows");
  aigen_rel_result_free(&reference);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare compact lazy profile lane");
  memset(&actual, 0, sizeof(actual));
  memset(&profile, 0, sizeof(profile));
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run compact lazy profile lane");
  expect(actual.table != NULL && actual.table->rows == rows &&
             aigen_rel_digest(actual.table) == digest,
         "compact lazy profile digest");
  expect(profile.node[0].kind == AIGEN_REL_NODE_SCAN &&
             profile.node[0].lazy == 1 &&
             profile.node[0].lazy_columns == 2 &&
             profile.node[0].lazy_rows > 0 &&
             profile.node[0].lazy_compact == 1,
         "compact lazy scan profile");
  expect(profile.node[1].kind == AIGEN_REL_NODE_FILTER &&
             profile.node[1].output_rows == 300,
         "compact lazy filter profile");
  aigen_rel_result_free(&actual);
  release_error[0] = '\0';
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release compact lazy lane");
  unlink(path);
}

static void write_operator_rows(const char *path, int decreasing_tail) {
  FILE *file = fopen(path, "wb");
  expect(file != NULL, "open operator fusion fixture");
  if (file != NULL) {
    for (uint32_t row = 0; row < 3000; ++row) {
      int64_t grp;
      if (decreasing_tail && row >= 2048)
        grp = 500 - (int64_t)row;
      else
        grp = row / 2u;
      fprintf(file, "%u\t%lld\t%u.%02u\n", row, (long long)grp, row,
              row % 100u);
    }
    expect(fclose(file) == 0, "close operator fusion fixture");
  }
}

static void scan_operator_fusion_fixture(void) {
  char group_path[128], unsorted_path[128], left_path[128], right_path[128];
  snprintf(group_path, sizeof group_path, "/tmp/aigen_rel_opg_%ld.tsv",
           (long)getpid());
  snprintf(unsorted_path, sizeof unsorted_path, "/tmp/aigen_rel_opu_%ld.tsv",
           (long)getpid());
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_opl_%ld.tsv",
           (long)getpid());
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_opr_%ld.tsv",
           (long)getpid());
  write_operator_rows(group_path, 0);
  write_operator_rows(unsorted_path, 1);
  write_operator_rows(left_path, 0);
  FILE *right_file = fopen(right_path, "wb");
  expect(right_file != NULL, "open right fixture");
  if (right_file != NULL) {
    for (uint32_t row = 0; row < 10; ++row)
      fprintf(right_file, "%u\t%u.%02u\n", row, row + 1u, row);
    expect(fclose(right_file) == 0, "close right fixture");
  }

  static aigen_rel_plan group_plan;
  char error[512] = "";
  memset(&group_plan, 0, sizeof group_plan);
  scan_table(&group_plan, 0, group_path, 3, 3);
  scan_col(&group_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&group_plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&group_plan, 0, 2, "amount", AIGEN_REL_TYPE_DEC2, 2);
  uint32_t gp_id = aigen_rel_expr_column(&group_plan, 0);
  uint32_t gp_limit = aigen_rel_expr_const_i64(&group_plan, 2500);
  aigen_rel_node *gp_filter = &group_plan.node[1];
  memset(gp_filter, 0, sizeof(*gp_filter));
  gp_filter->kind = AIGEN_REL_NODE_FILTER;
  gp_filter->u.filter.input = 0;
  gp_filter->u.filter.predicate = aigen_rel_expr_binary(
      &group_plan, AIGEN_REL_EXPR_LT, gp_id, gp_limit);
  aigen_rel_node *gp_group = &group_plan.node[2];
  memset(gp_group, 0, sizeof(*gp_group));
  gp_group->kind = AIGEN_REL_NODE_GROUP;
  gp_group->u.group.input = 1;
  gp_group->u.group.group_count = 1;
  gp_group->u.group.group_key[0] = aigen_rel_expr_column(&group_plan, 1);
  gp_group->u.group.aggregate_count = 2;
  gp_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  gp_group->u.group.aggregate[0].expr = aigen_rel_expr_column(&group_plan, 2);
  gp_group->u.group.aggregate[0].name = "sum_amount";
  gp_group->u.group.aggregate[0].result_type = AIGEN_REL_TYPE_DEC2;
  gp_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_COUNT;
  gp_group->u.group.aggregate[1].expr = AIGEN_REL_INVALID;
  gp_group->u.group.aggregate[1].name = "cnt";
  group_plan.node_count = 3;
  group_plan.root = 2;
  expect(aigen_rel_finalize(&group_plan, error, sizeof error),
         "finalize group operator fusion plan");
  check_plan_against_reference(&group_plan, "/tmp/aigen_rel_opgroup", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&group_plan, 1, &lane, error, sizeof error),
         "prepare group operator fusion lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &group_plan, &actual, &profile,
                                    error, sizeof error),
         "run group operator fusion profile");
  expect(actual.table != NULL && actual.table->rows == 1250,
         "group operator fusion rows");
  expect(profile.node[0].kind == AIGEN_REL_NODE_SCAN &&
             profile.node[0].mode == 2 && profile.node[0].fused == 1 &&
             profile.node[0].output_rows == 3000,
         "group operator fusion scan profile");
  expect(profile.node[1].kind == AIGEN_REL_NODE_FILTER &&
             profile.node[1].mode == 3 && profile.node[1].fused == 1 &&
             profile.node[1].selected_output == 0 &&
             profile.node[1].input_rows == 3000 &&
             profile.node[1].output_rows == 2500,
         "group operator fusion filter profile");
  expect(profile.node[2].kind == AIGEN_REL_NODE_GROUP &&
             profile.node[2].mode == 1 && profile.node[2].fused == 1 &&
             profile.node[2].input_rows == 2500 &&
             profile.node[2].output_rows == 1250,
         "group operator fusion group profile");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release group operator fusion lane");

  static aigen_rel_plan fallback_plan;
  memset(&fallback_plan, 0, sizeof fallback_plan);
  scan_table(&fallback_plan, 0, unsorted_path, 3, 3);
  scan_col(&fallback_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&fallback_plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&fallback_plan, 0, 2, "amount", AIGEN_REL_TYPE_DEC2, 2);
  uint32_t fb_id = aigen_rel_expr_column(&fallback_plan, 0);
  aigen_rel_node *fb_filter = &fallback_plan.node[1];
  memset(fb_filter, 0, sizeof(*fb_filter));
  fb_filter->kind = AIGEN_REL_NODE_FILTER;
  fb_filter->u.filter.input = 0;
  fb_filter->u.filter.predicate = aigen_rel_expr_binary(
      &fallback_plan, AIGEN_REL_EXPR_GE, fb_id,
      aigen_rel_expr_const_i64(&fallback_plan, 0));
  aigen_rel_node *fb_group = &fallback_plan.node[2];
  memset(fb_group, 0, sizeof(*fb_group));
  fb_group->kind = AIGEN_REL_NODE_GROUP;
  fb_group->u.group.input = 1;
  fb_group->u.group.group_count = 1;
  fb_group->u.group.group_key[0] = aigen_rel_expr_column(&fallback_plan, 1);
  fb_group->u.group.aggregate_count = 1;
  fb_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  fb_group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  fb_group->u.group.aggregate[0].name = "cnt";
  fallback_plan.node_count = 3;
  fallback_plan.root = 2;
  expect(aigen_rel_finalize(&fallback_plan, error, sizeof error),
         "finalize unsorted fallback plan");
  check_plan_against_reference(&fallback_plan, "/tmp/aigen_rel_opfback", NULL);

  static aigen_rel_plan join_plan;
  memset(&join_plan, 0, sizeof join_plan);
  scan_table(&join_plan, 0, left_path, 3, 3);
  scan_col(&join_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&join_plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&join_plan, 0, 2, "amount", AIGEN_REL_TYPE_DEC2, 2);
  scan_table(&join_plan, 1, right_path, 2, 2);
  scan_col(&join_plan, 1, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&join_plan, 1, 1, "cost", AIGEN_REL_TYPE_DEC2, 1);
  uint32_t jp_id = aigen_rel_expr_column(&join_plan, 0);
  aigen_rel_node *jp_filter = &join_plan.node[2];
  memset(jp_filter, 0, sizeof(*jp_filter));
  jp_filter->kind = AIGEN_REL_NODE_FILTER;
  jp_filter->u.filter.input = 0;
  jp_filter->u.filter.predicate = aigen_rel_expr_binary(
      &join_plan, AIGEN_REL_EXPR_LT, jp_id,
      aigen_rel_expr_const_i64(&join_plan, 2500));
  aigen_rel_node *jp_join = &join_plan.node[3];
  memset(jp_join, 0, sizeof(*jp_join));
  jp_join->kind = AIGEN_REL_NODE_JOIN;
  jp_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  jp_join->u.join.left = 2;
  jp_join->u.join.right = 1;
  jp_join->u.join.key_count = 1;
  jp_join->u.join.left_key[0] = aigen_rel_expr_column(&join_plan, 0);
  jp_join->u.join.right_key[0] = aigen_rel_expr_column(&join_plan, 0);
  jp_join->u.join.map_count = 3;
  jp_join->u.join.out_side[0] = 0;
  jp_join->u.join.out_column[0] = 0;
  jp_join->u.join.out_side[1] = 0;
  jp_join->u.join.out_column[1] = 2;
  jp_join->u.join.out_side[2] = 1;
  jp_join->u.join.out_column[2] = 1;
  join_plan.node_count = 4;
  join_plan.root = 3;
  expect(aigen_rel_finalize(&join_plan, error, sizeof error),
         "finalize join operator fusion plan");
  check_plan_against_reference(&join_plan, "/tmp/aigen_rel_opjoin", NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&join_plan, 1, &lane, error, sizeof error),
         "prepare join operator fusion lane");
  expect(aigen_rel_lane_run_profile(lane, &join_plan, &actual, &profile, error,
                                    sizeof error),
         "run join operator fusion profile");
  expect(actual.table != NULL && actual.table->rows == 10,
         "join operator fusion rows");
  aigen_rel_scan_pool_stats pool_stats;
  aigen_rel_lane_scan_pool_stats(lane, &pool_stats);
  expect(pool_stats.reserved_bytes >= (4u << 20) &&
             pool_stats.acquisitions >= 1 &&
             pool_stats.releases == pool_stats.acquisitions &&
             pool_stats.live_blocks == 0 &&
             pool_stats.peak_live_bytes > 0 &&
             pool_stats.buddy_reused_allocations >= 1 &&
             pool_stats.buddy_backing_allocations == 1,
         "scan pool reuses flow buddy single buffer lifecycle");
  expect(profile.node[0].mode == 2 && profile.node[0].fused == 1 &&
             profile.node[1].fused == 0,
         "join operator fusion scan profile");
  expect(profile.node[2].mode == 3 && profile.node[2].fused == 1 &&
             profile.node[2].output_rows == 2500,
         "join operator fusion filter profile");
  expect(profile.node[3].mode == 1 && profile.node[3].fused == 1 &&
             profile.node[3].output_rows == 10 &&
             profile.node[3].input_rows == 2500,
         "join operator fusion join profile");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release join operator fusion lane");

  static aigen_rel_plan direct_plan;
  memset(&direct_plan, 0, sizeof direct_plan);
  scan_table(&direct_plan, 0, left_path, 3, 3);
  scan_col(&direct_plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&direct_plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&direct_plan, 0, 2, "amount", AIGEN_REL_TYPE_DEC2, 2);
  scan_table(&direct_plan, 1, right_path, 2, 2);
  scan_col(&direct_plan, 1, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&direct_plan, 1, 1, "cost", AIGEN_REL_TYPE_DEC2, 1);
  aigen_rel_node *dp_join = &direct_plan.node[2];
  memset(dp_join, 0, sizeof(*dp_join));
  dp_join->kind = AIGEN_REL_NODE_JOIN;
  dp_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  dp_join->u.join.left = 0;
  dp_join->u.join.right = 1;
  dp_join->u.join.key_count = 1;
  dp_join->u.join.left_key[0] = aigen_rel_expr_column(&direct_plan, 0);
  dp_join->u.join.right_key[0] = aigen_rel_expr_column(&direct_plan, 0);
  dp_join->u.join.map_count = 2;
  dp_join->u.join.out_side[0] = 0;
  dp_join->u.join.out_column[0] = 0;
  dp_join->u.join.out_side[1] = 1;
  dp_join->u.join.out_column[1] = 1;
  direct_plan.node_count = 3;
  direct_plan.root = 2;
  expect(aigen_rel_finalize(&direct_plan, error, sizeof error),
         "finalize direct operator fusion plan");
  check_plan_against_reference(&direct_plan, "/tmp/aigen_rel_opdirect", NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&direct_plan, 1, &lane, error, sizeof error),
         "prepare direct operator fusion lane");
  expect(aigen_rel_lane_run_profile(lane, &direct_plan, &actual, &profile,
                                    error, sizeof error),
         "run direct operator fusion profile");
  expect(actual.table != NULL && actual.table->rows == 10,
         "direct operator fusion rows");
  expect(profile.node[0].mode == 2 && profile.node[0].fused == 1 &&
             profile.node[2].mode == 1 && profile.node[2].fused == 1 &&
             profile.node[2].input_rows == 3000 &&
             profile.node[2].output_rows == 10,
         "direct operator fusion profile");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release direct operator fusion lane");
  unlink(group_path);
  unlink(unsorted_path);
  unlink(left_path);
  unlink(right_path);
}

static void build_fanout_plan(aigen_rel_plan *plan, const char *path) {
  memset(plan, 0, sizeof(*plan));
  scan_table(plan, 0, path, 3, 3);
  scan_col(plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(plan, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(plan, 0, 2, "amount", AIGEN_REL_TYPE_DEC2, 2);
  uint32_t id = aigen_rel_expr_column(plan, 0);
  uint32_t limit = aigen_rel_expr_const_i64(plan, 2500);
  aigen_rel_node *filter = &plan->node[1];
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate =
      aigen_rel_expr_binary(plan, AIGEN_REL_EXPR_LT, id, limit);
  for (uint32_t node_index = 2; node_index <= 3; ++node_index) {
    aigen_rel_node *group = &plan->node[node_index];
    group->kind = AIGEN_REL_NODE_GROUP;
    group->u.group.input = node_index == 2 ? 1u : 0u;
    group->u.group.group_count = 1;
    group->u.group.group_key[0] = aigen_rel_expr_column(plan, 1);
    group->u.group.aggregate_count = 1;
    group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
    group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
    group->u.group.aggregate[0].name = "cnt";
  }
  aigen_rel_node *join = &plan->node[4];
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_INNER;
  join->u.join.left = 2;
  join->u.join.right = 3;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(plan, 0);
  join->u.join.map_count = 3;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 0;
  join->u.join.out_side[1] = 0;
  join->u.join.out_column[1] = 1;
  join->u.join.out_side[2] = 1;
  join->u.join.out_column[2] = 1;
  plan->node_count = 5;
  plan->root = 4;
}

static void scan_fanout_fixture(void) {
  char sorted_path[128], unsorted_path[128];
  snprintf(sorted_path, sizeof sorted_path, "/tmp/aigen_rel_fanout_%ld.tsv",
           (long)getpid());
  snprintf(unsorted_path, sizeof unsorted_path,
           "/tmp/aigen_rel_fanout_unsorted_%ld.tsv", (long)getpid());
  write_operator_rows(sorted_path, 0);
  write_operator_rows(unsorted_path, 1);
  static aigen_rel_plan plan;
  build_fanout_plan(&plan, sorted_path);
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize fanout plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_fanout", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare fanout lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run fanout profile");
  expect(actual.table != NULL && actual.table->rows == 1250,
         "fanout profile rows");
  expect(profile.node[0].kind == AIGEN_REL_NODE_SCAN &&
             profile.node[0].mode == 3 && profile.node[0].fused == 1 &&
             profile.node[0].consumers == 2 &&
             profile.node[0].branches == 2 &&
             profile.node[0].output_rows == 3000,
         "fanout scan profile");
  expect(profile.node[1].kind == AIGEN_REL_NODE_FILTER &&
             profile.node[1].mode == 3 && profile.node[1].fused == 1 &&
             profile.node[1].selected_output == 0 &&
             profile.node[1].input_rows == 3000 &&
             profile.node[1].output_rows == 2500,
         "fanout filter profile");
  expect(profile.node[2].kind == AIGEN_REL_NODE_GROUP &&
             profile.node[2].mode == 1 && profile.node[2].fused == 1 &&
             profile.node[2].input_rows == 2500 &&
             profile.node[2].output_rows == 1250,
         "fanout first group profile");
  expect(profile.node[3].kind == AIGEN_REL_NODE_GROUP &&
             profile.node[3].mode == 1 && profile.node[3].fused == 1 &&
             profile.node[3].input_rows == 3000 &&
             profile.node[3].output_rows == 1500,
         "fanout second group profile");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release fanout lane");

  static aigen_rel_plan unsorted_plan;
  build_fanout_plan(&unsorted_plan, unsorted_path);
  expect(aigen_rel_finalize(&unsorted_plan, error, sizeof error),
         "finalize unsorted fanout plan");
  check_plan_against_reference(&unsorted_plan, "/tmp/aigen_rel_fanout_unsorted",
                               NULL);
  unlink(sorted_path);
  unlink(unsorted_path);
}

static void build_semi_swap_plan(aigen_rel_plan *plan, const char *left_path,
                                 const char *right_path,
                                 aigen_rel_join_kind kind, int64_t threshold) {
  memset(plan, 0, sizeof(*plan));
  scan_table(plan, 0, left_path, 2, 2);
  scan_col(plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(plan, 0, 1, "label", AIGEN_REL_TYPE_STR, 1);
  scan_table(plan, 1, right_path, 3, 3);
  scan_col(plan, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(plan, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_col(plan, 1, 2, "tag", AIGEN_REL_TYPE_STR, 2);
  aigen_rel_node *filter = &plan->node[2];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 1;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(plan, 1),
      aigen_rel_expr_const_i64(plan, threshold));
  aigen_rel_node *join = &plan->node[3];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = kind;
  join->u.join.left = 0;
  join->u.join.right = 2;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(plan, 0);
  plan->node_count = 4;
  plan->root = 3;
}

static void semi_join_stream_fixture(void) {
  char left_path[128], right_path[128];
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_swap_left_%ld.tsv",
           (long)getpid());
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_swap_right_%ld.tsv",
           (long)getpid());
  FILE *left = fopen(left_path, "wb");
  expect(left != NULL, "open swapped join left fixture");
  if (left != NULL) {
    for (uint32_t row = 0; row < 90; ++row)
      fprintf(left, "%u\tL%02u\n", row % 30u, row);
    expect(fclose(left) == 0, "close swapped join left fixture");
  }
  FILE *right = fopen(right_path, "wb");
  expect(right != NULL, "open swapped join right fixture");
  if (right != NULL) {
    for (uint32_t row = 0; row < 3000; ++row)
      fprintf(right, "%u\t%u\tT%04u\n", row % 25u, row % 1000u, row);
    expect(fclose(right) == 0, "close swapped join right fixture");
  }
  char error[512] = "";
  static aigen_rel_plan plan;
  build_semi_swap_plan(&plan, left_path, right_path, AIGEN_REL_JOIN_SEMI, 200);
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize swapped semi plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_swap_semi", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare swapped semi lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run swapped semi profile");
  expect(actual.table != NULL && actual.table->rows == 75,
         "swapped semi profile rows");
  expect(profile.node[1].kind == AIGEN_REL_NODE_SCAN &&
             profile.node[1].mode == 2 && profile.node[1].fused == 1 &&
             profile.node[1].skipped_columns == 1,
         "swapped semi scan profile");
  expect(profile.node[2].kind == AIGEN_REL_NODE_FILTER &&
             profile.node[2].mode == 3 && profile.node[2].fused == 1 &&
             profile.node[2].output_rows == 2400,
         "swapped semi filter profile");
  expect(profile.node[3].kind == AIGEN_REL_NODE_JOIN &&
             profile.node[3].mode == 2 && profile.node[3].fused == 1 &&
             profile.node[3].join_host_probe == 1 &&
             profile.node[3].build_rows == 90 &&
             profile.node[3].probe_rows == 2400 &&
             profile.node[3].output_rows == 75,
         "swapped semi join profile");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release swapped semi lane");

  static aigen_rel_plan anti_plan;
  build_semi_swap_plan(&anti_plan, left_path, right_path,
                       AIGEN_REL_JOIN_ANTI, 200);
  expect(aigen_rel_finalize(&anti_plan, error, sizeof error),
         "finalize swapped anti plan");
  check_plan_against_reference(&anti_plan, "/tmp/aigen_rel_swap_anti", NULL);
  aigen_rel_lane *anti_lane = NULL;
  expect(aigen_rel_lane_prepare(&anti_plan, 1, &anti_lane, error,
                                sizeof error),
         "prepare swapped anti lane");
  aigen_rel_result anti_actual;
  aigen_rel_profile anti_profile;
  expect(aigen_rel_lane_run_profile(anti_lane, &anti_plan, &anti_actual,
                                    &anti_profile, error, sizeof error),
         "run swapped anti profile");
  expect(anti_actual.table != NULL && anti_actual.table->rows == 15,
         "swapped anti profile rows");
  expect(anti_profile.node[3].mode == 2 && anti_profile.node[3].fused == 1,
         "swapped anti join profile");
  aigen_rel_result_free(&anti_actual);
  expect(aigen_rel_lane_release(anti_lane, release_error,
                                sizeof(release_error)),
         "release swapped anti lane");

  static aigen_rel_plan fallback_plan;
  build_semi_swap_plan(&fallback_plan, left_path, right_path,
                       AIGEN_REL_JOIN_SEMI, 950);
  expect(aigen_rel_finalize(&fallback_plan, error, sizeof error),
         "finalize swapped fallback plan");
  check_plan_against_reference(&fallback_plan, "/tmp/aigen_rel_swap_fallback",
                               NULL);
  aigen_rel_lane *fallback_lane = NULL;
  expect(aigen_rel_lane_prepare(&fallback_plan, 1, &fallback_lane, error,
                                sizeof error),
         "prepare swapped fallback lane");
  aigen_rel_result fallback_actual;
  aigen_rel_profile fallback_profile;
  expect(aigen_rel_lane_run_profile(fallback_lane, &fallback_plan,
                                    &fallback_actual, &fallback_profile, error,
                                    sizeof error),
         "run swapped fallback profile");
  expect(fallback_profile.node[3].mode == 0 &&
             fallback_profile.node[3].fused == 0,
         "swapped fallback join profile");
  aigen_rel_result_free(&fallback_actual);
  expect(aigen_rel_lane_release(fallback_lane, release_error,
                                sizeof(release_error)),
         "release swapped fallback lane");
  unlink(left_path);
  unlink(right_path);
}

static void build_normal_semi_plan(aigen_rel_plan *plan, const char *left_path,
                                   const char *right_path,
                                   aigen_rel_join_kind kind) {
  memset(plan, 0, sizeof(*plan));
  scan_table(plan, 0, left_path, 2, 2);
  scan_col(plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(plan, 0, 1, "label", AIGEN_REL_TYPE_STR, 1);
  scan_table(plan, 1, right_path, 3, 3);
  scan_col(plan, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(plan, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_col(plan, 1, 2, "tag", AIGEN_REL_TYPE_STR, 2);
  aigen_rel_node *extra = &plan->node[2];
  memset(extra, 0, sizeof(*extra));
  extra->kind = AIGEN_REL_NODE_FILTER;
  extra->u.filter.input = 1;
  extra->u.filter.predicate = aigen_rel_expr_binary(
      plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(plan, 1),
      aigen_rel_expr_const_i64(plan, 0));
  aigen_rel_node *filter = &plan->node[3];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 1;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(plan, 1),
      aigen_rel_expr_const_i64(plan, 0));
  aigen_rel_node *join = &plan->node[4];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = kind;
  join->u.join.left = 0;
  join->u.join.right = 3;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(plan, 0);
  plan->node_count = 5;
  plan->root = 4;
}

static void semi_sorted_merge_fixture(void) {
  char left_path[128], right_path[128], unsorted_path[128];
  char normal_left_path[128], normal_right_path[128];
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_sm_sleft_%ld.tsv",
           (long)getpid());
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_sm_sright_%ld.tsv",
           (long)getpid());
  snprintf(unsorted_path, sizeof unsorted_path,
           "/tmp/aigen_rel_sm_sunsorted_%ld.tsv", (long)getpid());
  snprintf(normal_left_path, sizeof normal_left_path,
           "/tmp/aigen_rel_sm_nleft_%ld.tsv", (long)getpid());
  snprintf(normal_right_path, sizeof normal_right_path,
           "/tmp/aigen_rel_sm_nright_%ld.tsv", (long)getpid());
  FILE *left = fopen(left_path, "wb");
  expect(left != NULL, "open sorted semi left fixture");
  if (left != NULL) {
    for (uint32_t row = 0; row < 4096; ++row)
      fprintf(left, "%u\tL%04u\n", row, row);
    expect(fclose(left) == 0, "close sorted semi left fixture");
  }
  FILE *right = fopen(right_path, "wb");
  expect(right != NULL, "open sorted semi right fixture");
  if (right != NULL) {
    for (uint32_t row = 0; row < 16384; ++row)
      fprintf(right, "%u\t%u\tT%04u\n", (row / 2u) * 2u, row, row);
    expect(fclose(right) == 0, "close sorted semi right fixture");
  }
  FILE *unsorted = fopen(unsorted_path, "wb");
  expect(unsorted != NULL, "open unsorted semi right fixture");
  if (unsorted != NULL) {
    for (uint32_t row = 0; row < 16384; ++row) {
      uint32_t key = row < 2048u ? row * 2u : 0u;
      fprintf(unsorted, "%u\t%u\tU%04u\n", key, row, row);
    }
    expect(fclose(unsorted) == 0, "close unsorted semi right fixture");
  }
  FILE *normal_left = fopen(normal_left_path, "wb");
  expect(normal_left != NULL, "open normal semi left fixture");
  if (normal_left != NULL) {
    for (uint32_t row = 0; row < 4096; ++row)
      fprintf(normal_left, "%u\tN%04u\n", row * 16u, row);
    expect(fclose(normal_left) == 0, "close normal semi left fixture");
  }
  FILE *normal_right = fopen(normal_right_path, "wb");
  expect(normal_right != NULL, "open normal semi right fixture");
  if (normal_right != NULL) {
    for (uint32_t row = 0; row < 16384; ++row)
      fprintf(normal_right, "%u\t%u\tM%04u\n", (row / 2u) * 16u, row,
              row);
    expect(fclose(normal_right) == 0, "close normal semi right fixture");
  }
  char error[512] = "";
  char release_error[256] = "";
  aigen_rel_result actual;
  aigen_rel_profile profile;
  aigen_rel_lane *lane = NULL;
  static aigen_rel_plan plan;

  build_semi_swap_plan(&plan, left_path, right_path, AIGEN_REL_JOIN_SEMI, 0);
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize sorted swapped semi plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_sm_semi_chain", NULL);
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare sorted swapped semi lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run sorted swapped semi profile");
  expect(actual.table != NULL && actual.table->rows == 2048 &&
             profile.node[3].join_sorted_merge == 1 &&
             profile.node[3].join_host_probe == 0 &&
             profile.node[3].mode == 2 && profile.node[3].fused == 1 &&
             profile.node[3].build_rows == 4096 &&
             profile.node[1].scan_runtime_filter == 0 &&
             profile.node[3].probe_rows == 16384,
         "sorted swapped semi streams cursor");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release sorted swapped semi lane");

  static aigen_rel_plan anti_plan;
  build_semi_swap_plan(&anti_plan, left_path, right_path,
                       AIGEN_REL_JOIN_ANTI, 0);
  expect(aigen_rel_finalize(&anti_plan, error, sizeof error),
         "finalize sorted swapped anti plan");
  check_plan_against_reference(&anti_plan, "/tmp/aigen_rel_sm_anti_chain",
                               NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&anti_plan, 1, &lane, error, sizeof error),
         "prepare sorted swapped anti lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &anti_plan, &actual, &profile, error,
                                    sizeof error),
         "run sorted swapped anti profile");
  expect(actual.table != NULL && actual.table->rows == 2048 &&
             profile.node[3].join_sorted_merge == 1 &&
             profile.node[3].mode == 2,
         "sorted swapped anti streams cursor");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release sorted swapped anti lane");

  static aigen_rel_plan unsorted_plan;
  build_semi_swap_plan(&unsorted_plan, left_path, unsorted_path,
                       AIGEN_REL_JOIN_SEMI, 0);
  expect(aigen_rel_finalize(&unsorted_plan, error, sizeof error),
         "finalize unsorted swapped semi plan");
  check_plan_against_reference(&unsorted_plan,
                               "/tmp/aigen_rel_sm_semi_unsorted", NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&unsorted_plan, 1, &lane, error,
                                sizeof error),
         "prepare unsorted swapped semi lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &unsorted_plan, &actual, &profile,
                                    error, sizeof error),
         "run unsorted swapped semi profile");
  expect(actual.table != NULL && actual.table->rows == 2048 &&
             profile.node[3].join_sorted_merge == 0,
         "mid-stream semi probe disorder falls back exact");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release unsorted swapped semi lane");

  static aigen_rel_plan normal_plan;
  build_normal_semi_plan(&normal_plan, normal_left_path, normal_right_path,
                         AIGEN_REL_JOIN_SEMI);
  expect(aigen_rel_finalize(&normal_plan, error, sizeof error),
         "finalize normal sorted semi plan");
  check_plan_against_reference(&normal_plan, "/tmp/aigen_rel_sm_semi_normal",
                               NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&normal_plan, 1, &lane, error, sizeof error),
         "prepare normal sorted semi lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &normal_plan, &actual, &profile,
                                    error, sizeof error),
         "run normal sorted semi profile");
  expect(actual.table != NULL && actual.table->rows == 4096 &&
             profile.node[4].join_sorted_merge == 1 &&
             profile.node[4].fused == 0,
         "normal sorted semi streams cursor");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release normal sorted semi lane");

  static aigen_rel_plan normal_anti;
  build_normal_semi_plan(&normal_anti, normal_left_path, normal_right_path,
                         AIGEN_REL_JOIN_ANTI);
  expect(aigen_rel_finalize(&normal_anti, error, sizeof error),
         "finalize normal sorted anti plan");
  check_plan_against_reference(&normal_anti, "/tmp/aigen_rel_sm_anti_normal",
                               NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&normal_anti, 1, &lane, error, sizeof error),
         "prepare normal sorted anti lane");
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &normal_anti, &actual, &profile,
                                    error, sizeof error),
         "run normal sorted anti profile");
  expect(actual.table != NULL && actual.table->rows == 0 &&
             profile.node[4].join_sorted_merge == 1 &&
             profile.node[4].fused == 0,
         "normal sorted anti streams cursor");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release normal sorted anti lane");

  unlink(left_path);
  unlink(right_path);
  unlink(unsorted_path);
  unlink(normal_left_path);
  unlink(normal_right_path);
}

static void runtime_filter_join_fixture(void) {
  char right_path[128], probe_path[128];
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_rt_right_%ld.tsv",
           (long)getpid());
  snprintf(probe_path, sizeof probe_path, "/tmp/aigen_rel_rt_probe_%ld.tsv",
           (long)getpid());
  FILE *right = fopen(right_path, "wb");
  expect(right != NULL, "open runtime filter right fixture");
  if (right != NULL) {
    for (uint32_t row = 0; row < 1024; ++row)
      fprintf(right, "%u\t%u\tR%04u\n", row, row * 3u, row);
    expect(fclose(right) == 0, "close runtime filter right fixture");
  }
  FILE *probe = fopen(probe_path, "wb");
  expect(probe != NULL, "open runtime filter probe fixture");
  if (probe != NULL) {
    for (uint32_t row = 0; row < 16384; ++row)
      fprintf(probe, "%u\t%u\tP%04u\n", (row * 73u) % 2048u, row, row);
    expect(fclose(probe) == 0, "close runtime filter probe fixture");
  }
  char error[512] = "";
  char release_error[256] = "";
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, right_path, 3, 3);
  scan_col(&plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "cost", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 0, 2, "extra", AIGEN_REL_TYPE_STR, 2);
  scan_table(&plan, 1, probe_path, 3, 3);
  scan_col(&plan, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 1, 2, "extra", AIGEN_REL_TYPE_STR, 2);
  aigen_rel_node *join = &plan.node[2];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_INNER;
  join->u.join.left = 1;
  join->u.join.right = 0;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.map_count = 2;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 1;
  join->u.join.out_side[1] = 1;
  join->u.join.out_column[1] = 1;
  plan.node_count = 3;
  plan.root = 2;
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize runtime filter join plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_runtime_join", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare runtime filter join lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run runtime filter join profile");
  expect(actual.table != NULL && actual.table->rows == 8192 &&
             profile.node[1].scan_runtime_filter == 1,
         "runtime join bitmap filters chain scan");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release runtime filter join lane");
  unlink(right_path);
  unlink(probe_path);
}

static void dense_group_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_dense_group_%ld.tsv",
           (long)getpid());
  FILE *file = fopen(path, "wb");
  expect(file != NULL, "open dense group fixture");
  if (file != NULL) {
    for (uint32_t row = 0; row < 4096; ++row) {
      int key = -25 + (int)((row * 13u) % 50u);
      fprintf(file, "%d\t%u\n", key, row % 1000u);
    }
    expect(fclose(file) == 0, "close dense group fixture");
  }
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, path, 2, 2);
  scan_col(&plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "val", AIGEN_REL_TYPE_I64, 1);
  aigen_rel_node *filter = &plan.node[1];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&plan, 1),
      aigen_rel_expr_const_i64(&plan, 100));
  aigen_rel_node *group = &plan.node[2];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 1;
  group->u.group.group_count = 1;
  group->u.group.group_key[0] = aigen_rel_expr_column(&plan, 0);
  group->u.group.aggregate_count = 4;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[1].expr = aigen_rel_expr_column(&plan, 1);
  group->u.group.aggregate[2].kind = AIGEN_REL_AGG_MIN;
  group->u.group.aggregate[2].expr = aigen_rel_expr_column(&plan, 1);
  group->u.group.aggregate[3].kind = AIGEN_REL_AGG_MAX;
  group->u.group.aggregate[3].expr = aigen_rel_expr_column(&plan, 1);
  plan.node_count = 3;
  plan.root = 2;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize dense group plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_dense_group_out", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare dense group lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run dense group profile");
  expect(actual.table != NULL && actual.table->rows == 50,
         "dense group output rows");
  expect(profile.node[2].kind == AIGEN_REL_NODE_GROUP &&
             profile.node[2].group_domain == 1 && profile.node[2].mode == 0 &&
             profile.node[2].buckets == 50,
         "dense group profile uses direct domain slots");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release dense group lane");
  unlink(path);
}

static void host_join_build_fixture(void) {
  char left_path[128], right_path[128];
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_hb_left_%ld.tsv",
           (long)getpid());
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_hb_right_%ld.tsv",
           (long)getpid());
  FILE *left = fopen(left_path, "wb");
  expect(left != NULL, "open host join build left fixture");
  if (left != NULL) {
    for (uint32_t row = 0; row < 6000; ++row)
      fprintf(left, "%u\t%u\n", row % 2000u, row);
    expect(fclose(left) == 0, "close host join build left fixture");
  }
  FILE *right = fopen(right_path, "wb");
  expect(right != NULL, "open host join build right fixture");
  if (right != NULL) {
    for (uint32_t row = 0; row < 4000; ++row)
      fprintf(right, "%u\t%u\n", row % 1000u, row);
    expect(fclose(right) == 0, "close host join build right fixture");
  }
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, left_path, 2, 2);
  scan_col(&plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "val", AIGEN_REL_TYPE_I64, 1);
  scan_table(&plan, 1, right_path, 2, 2);
  scan_col(&plan, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 1, 1, "cost", AIGEN_REL_TYPE_I64, 1);
  aigen_rel_node *filter = &plan.node[2];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 1;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&plan, 0),
      aigen_rel_expr_const_i64(&plan, 500));
  aigen_rel_node *join = &plan.node[3];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_INNER;
  join->u.join.left = 0;
  join->u.join.right = 2;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.map_count = 3;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 0;
  join->u.join.out_side[1] = 0;
  join->u.join.out_column[1] = 1;
  join->u.join.out_side[2] = 1;
  join->u.join.out_column[2] = 1;
  plan.node_count = 4;
  plan.root = 3;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize host join build plan");
  expect(aigen_rel_join_host_build(&plan, 3, 0),
         "host join build admits filtered single int key");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_host_join_build_out",
                               NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare host join build lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run host join build profile");
  expect(actual.table != NULL && actual.table->rows == 6000,
         "host join build output rows");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release host join build lane");
  unlink(left_path);
  unlink(right_path);
}

static uint32_t host_join_filter_key(uint32_t row) {
  return (uint32_t)(((uint64_t)row * 2654435761ull) % 500000ull);
}

static void join_prefilter_fixture(void) {
  char left_path[128], right_path[128];
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_pf_left_%ld.tsv",
           (long)getpid());
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_pf_right_%ld.tsv",
           (long)getpid());
  const uint32_t right_rows = 131072;
  FILE *left = fopen(left_path, "wb");
  expect(left != NULL, "open join prefilter left fixture");
  if (left != NULL) {
    for (uint32_t row = 0; row < 64; ++row)
      fprintf(left, "%u\t0\t%u\n", (row % 16u) * 2000u, row);
    expect(fclose(left) == 0, "close join prefilter left fixture");
  }
  FILE *right = fopen(right_path, "wb");
  expect(right != NULL, "open join prefilter right fixture");
  if (right != NULL) {
    for (uint32_t row = 0; row < right_rows; ++row)
      fprintf(right, "%u\t0\t%u\n", row, row);
    expect(fclose(right) == 0, "close join prefilter right fixture");
  }
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, left_path, 3, 3);
  scan_col(&plan, 0, 0, "key1", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "key2", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 0, 2, "val", AIGEN_REL_TYPE_I32, 2);
  scan_table(&plan, 1, right_path, 3, 3);
  scan_col(&plan, 1, 0, "key1", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 1, 1, "key2", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 1, 2, "cost", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *filter = &plan.node[2];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 1;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&plan, 0),
      aigen_rel_expr_const_i64(&plan, 0));
  aigen_rel_node *join = &plan.node[3];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_INNER;
  join->u.join.left = 0;
  join->u.join.right = 2;
  join->u.join.key_count = 2;
  join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.left_key[1] = aigen_rel_expr_column(&plan, 1);
  join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.right_key[1] = aigen_rel_expr_column(&plan, 1);
  join->u.join.map_count = 3;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 0;
  join->u.join.out_side[1] = 0;
  join->u.join.out_column[1] = 2;
  join->u.join.out_side[2] = 1;
  join->u.join.out_column[2] = 2;
  plan.node_count = 4;
  plan.root = 3;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize join prefilter plan");
  if (error[0])
    fprintf(stderr, "join prefilter finalize error: %s\n", error);
  check_plan_against_reference(&plan, "/tmp/aigen_rel_join_prefilter_out",
                               NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare join prefilter lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  memset(&profile, 0, sizeof(profile));
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run join prefilter profile");
  expect(actual.table != NULL && actual.table->rows == 64 &&
             profile.node[3].join_prefilter == 1 &&
             profile.node[3].build_rows < right_rows &&
             profile.node[3].join_prefilter_saved_rows ==
                 right_rows - profile.node[3].build_rows,
         "join prefilter compacts skewed multi-key build");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release join prefilter lane");

  static aigen_rel_plan wide_plan;
  memset(&wide_plan, 0, sizeof wide_plan);
  scan_table(&wide_plan, 0, left_path, 3, 3);
  scan_col(&wide_plan, 0, 0, "key", AIGEN_REL_TYPE_I64, 0);
  scan_col(&wide_plan, 0, 1, "key2", AIGEN_REL_TYPE_I32, 1);
  scan_col(&wide_plan, 0, 2, "val", AIGEN_REL_TYPE_I32, 2);
  scan_table(&wide_plan, 1, right_path, 3, 3);
  scan_col(&wide_plan, 1, 0, "key", AIGEN_REL_TYPE_I64, 0);
  scan_col(&wide_plan, 1, 1, "key2", AIGEN_REL_TYPE_I32, 1);
  scan_col(&wide_plan, 1, 2, "cost", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *wide_join = &wide_plan.node[2];
  memset(wide_join, 0, sizeof(*wide_join));
  wide_join->kind = AIGEN_REL_NODE_JOIN;
  wide_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  wide_join->u.join.left = 0;
  wide_join->u.join.right = 1;
  wide_join->u.join.key_count = 1;
  wide_join->u.join.left_key[0] = aigen_rel_expr_column(&wide_plan, 0);
  wide_join->u.join.right_key[0] = aigen_rel_expr_column(&wide_plan, 0);
  wide_join->u.join.map_count = 2;
  wide_join->u.join.out_side[0] = 0;
  wide_join->u.join.out_column[0] = 2;
  wide_join->u.join.out_side[1] = 1;
  wide_join->u.join.out_column[1] = 2;
  wide_plan.node_count = 3;
  wide_plan.root = 2;
  error[0] = '\0';
  expect(aigen_rel_finalize(&wide_plan, error, sizeof error),
         "finalize wide join prefilter plan");
  check_plan_against_reference(&wide_plan, "/tmp/aigen_rel_pf_wide_out",
                               NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&wide_plan, 1, &lane, error, sizeof error),
         "prepare wide join prefilter lane");
  memset(&profile, 0, sizeof(profile));
  expect(aigen_rel_lane_run_profile(lane, &wide_plan, &actual, &profile, error,
                                    sizeof error),
         "run wide join prefilter profile");
  expect(actual.table != NULL && actual.table->rows == 64 &&
             profile.node[2].join_prefilter == 1 &&
             profile.node[2].build_rows < right_rows,
         "wide key join prefilter compacts build");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release wide join prefilter lane");

  static aigen_rel_plan key3_plan;
  memset(&key3_plan, 0, sizeof key3_plan);
  scan_table(&key3_plan, 0, left_path, 3, 3);
  scan_col(&key3_plan, 0, 0, "key1", AIGEN_REL_TYPE_I32, 0);
  scan_col(&key3_plan, 0, 1, "key2", AIGEN_REL_TYPE_I32, 1);
  scan_col(&key3_plan, 0, 2, "key3", AIGEN_REL_TYPE_I32, 2);
  scan_table(&key3_plan, 1, right_path, 3, 3);
  scan_col(&key3_plan, 1, 0, "key1", AIGEN_REL_TYPE_I32, 0);
  scan_col(&key3_plan, 1, 1, "key2", AIGEN_REL_TYPE_I32, 1);
  scan_col(&key3_plan, 1, 2, "key3", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *key3_join = &key3_plan.node[2];
  memset(key3_join, 0, sizeof(*key3_join));
  key3_join->kind = AIGEN_REL_NODE_JOIN;
  key3_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  key3_join->u.join.left = 0;
  key3_join->u.join.right = 1;
  key3_join->u.join.key_count = 3;
  for (uint32_t k = 0; k < 3; ++k) {
    key3_join->u.join.left_key[k] = aigen_rel_expr_column(&key3_plan, k);
    key3_join->u.join.right_key[k] = aigen_rel_expr_column(&key3_plan, k);
  }
  key3_join->u.join.map_count = 1;
  key3_join->u.join.out_side[0] = 0;
  key3_join->u.join.out_column[0] = 0;
  key3_plan.node_count = 3;
  key3_plan.root = 2;
  error[0] = '\0';
  expect(aigen_rel_finalize(&key3_plan, error, sizeof error),
         "finalize three-key join plan");
  check_plan_against_reference(&key3_plan, "/tmp/aigen_rel_pf_key3_out",
                               NULL);

  static aigen_rel_plan expr_plan;
  memset(&expr_plan, 0, sizeof expr_plan);
  scan_table(&expr_plan, 0, left_path, 3, 3);
  scan_col(&expr_plan, 0, 0, "key1", AIGEN_REL_TYPE_I32, 0);
  scan_col(&expr_plan, 0, 1, "key2", AIGEN_REL_TYPE_I32, 1);
  scan_col(&expr_plan, 0, 2, "val", AIGEN_REL_TYPE_I32, 2);
  scan_table(&expr_plan, 1, right_path, 3, 3);
  scan_col(&expr_plan, 1, 0, "key1", AIGEN_REL_TYPE_I32, 0);
  scan_col(&expr_plan, 1, 1, "key2", AIGEN_REL_TYPE_I32, 1);
  scan_col(&expr_plan, 1, 2, "cost", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *expr_join = &expr_plan.node[2];
  memset(expr_join, 0, sizeof(*expr_join));
  expr_join->kind = AIGEN_REL_NODE_JOIN;
  expr_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  expr_join->u.join.left = 0;
  expr_join->u.join.right = 1;
  expr_join->u.join.key_count = 1;
  expr_join->u.join.left_key[0] = aigen_rel_expr_binary(
      &expr_plan, AIGEN_REL_EXPR_ADD, aigen_rel_expr_column(&expr_plan, 0),
      aigen_rel_expr_const_i64(&expr_plan, 0));
  expr_join->u.join.right_key[0] = aigen_rel_expr_column(&expr_plan, 0);
  expr_join->u.join.map_count = 1;
  expr_join->u.join.out_side[0] = 0;
  expr_join->u.join.out_column[0] = 2;
  expr_plan.node_count = 3;
  expr_plan.root = 2;
  error[0] = '\0';
  expect(aigen_rel_finalize(&expr_plan, error, sizeof error),
         "finalize expression-key join plan");
  check_plan_against_reference(&expr_plan, "/tmp/aigen_rel_pf_expr_out", NULL);

  char skip_right_path[128];
  snprintf(skip_right_path, sizeof skip_right_path,
           "/tmp/aigen_rel_pf_skip_right_%ld.tsv", (long)getpid());
  FILE *skip_right = fopen(skip_right_path, "wb");
  expect(skip_right != NULL, "open join prefilter skip fixture");
  if (skip_right != NULL) {
    for (uint32_t row = 0; row < right_rows; ++row)
      fprintf(skip_right, "999999\t0\t%u\n", row);
    expect(fclose(skip_right) == 0, "close join prefilter skip fixture");
  }
  static aigen_rel_plan skip_plan;
  memset(&skip_plan, 0, sizeof skip_plan);
  scan_table(&skip_plan, 0, left_path, 3, 3);
  scan_col(&skip_plan, 0, 0, "key1", AIGEN_REL_TYPE_I32, 0);
  scan_col(&skip_plan, 0, 1, "key2", AIGEN_REL_TYPE_I32, 1);
  scan_col(&skip_plan, 0, 2, "val", AIGEN_REL_TYPE_I32, 2);
  scan_table(&skip_plan, 1, skip_right_path, 3, 3);
  scan_col(&skip_plan, 1, 0, "key1", AIGEN_REL_TYPE_I32, 0);
  scan_col(&skip_plan, 1, 1, "key2", AIGEN_REL_TYPE_I32, 1);
  scan_col(&skip_plan, 1, 2, "cost", AIGEN_REL_TYPE_I32, 2);
  aigen_rel_node *skip_join = &skip_plan.node[2];
  memset(skip_join, 0, sizeof(*skip_join));
  skip_join->kind = AIGEN_REL_NODE_JOIN;
  skip_join->u.join.kind = AIGEN_REL_JOIN_INNER;
  skip_join->u.join.left = 0;
  skip_join->u.join.right = 1;
  skip_join->u.join.key_count = 1;
  skip_join->u.join.left_key[0] = aigen_rel_expr_column(&skip_plan, 0);
  skip_join->u.join.right_key[0] = aigen_rel_expr_column(&skip_plan, 0);
  skip_join->u.join.map_count = 1;
  skip_join->u.join.out_side[0] = 0;
  skip_join->u.join.out_column[0] = 2;
  skip_plan.node_count = 3;
  skip_plan.root = 2;
  error[0] = '\0';
  expect(aigen_rel_finalize(&skip_plan, error, sizeof error),
         "finalize skip join prefilter plan");
  check_plan_against_reference(&skip_plan, "/tmp/aigen_rel_pf_skip_out", NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&skip_plan, 1, &lane, error, sizeof error),
         "prepare skip join prefilter lane");
  memset(&profile, 0, sizeof(profile));
  expect(aigen_rel_lane_run_profile(lane, &skip_plan, &actual, &profile, error,
                                    sizeof error),
         "run skip join prefilter profile");
  expect(actual.table != NULL && actual.table->rows == 0 &&
             profile.node[2].join_prefilter == 0,
         "join prefilter skips low-reduction build");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release skip join prefilter lane");
  unlink(skip_right_path);
  unlink(left_path);
  unlink(right_path);
}

static void host_join_filter_fixture(void) {
  char left_path[128], right_path[128];
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_hf_left_%ld.tsv",
           (long)getpid());
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_hf_right_%ld.tsv",
           (long)getpid());
  const uint32_t probe_rows = 262144;
  FILE *left = fopen(left_path, "wb");
  expect(left != NULL, "open host join filter probe fixture");
  if (left != NULL) {
    for (uint32_t row = 0; row < probe_rows; ++row)
      fprintf(left, "%u\t%u\n", host_join_filter_key(row), row);
    expect(fclose(left) == 0, "close host join filter probe fixture");
  }
  FILE *right = fopen(right_path, "wb");
  expect(right != NULL, "open host join filter build fixture");
  if (right != NULL) {
    for (uint32_t row = 0; row < 128; ++row) {
      uint32_t key = row < 8 ? host_join_filter_key(1000u + row * 1000u)
                             : 500000u + row;
      fprintf(right, "%u\t%u\n", key, row);
    }
    expect(fclose(right) == 0, "close host join filter build fixture");
  }
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, left_path, 2, 2);
  scan_col(&plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_table(&plan, 1, right_path, 2, 2);
  scan_col(&plan, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 1, 1, "cost", AIGEN_REL_TYPE_I32, 1);
  aigen_rel_node *join = &plan.node[2];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_INNER;
  join->u.join.left = 0;
  join->u.join.right = 1;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.map_count = 3;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 0;
  join->u.join.out_side[1] = 1;
  join->u.join.out_column[1] = 1;
  join->u.join.out_side[2] = 0;
  join->u.join.out_column[2] = 1;
  plan.node_count = 3;
  plan.root = 2;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize host join filter plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_host_join_filter_out",
                               NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare host join filter lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run host join filter profile");
  expect(actual.table != NULL && actual.table->rows == 8 &&
             profile.node[2].join_host_probe == 1 &&
             profile.node[2].build_rows == 128 &&
             profile.node[2].probe_rows == probe_rows,
         "host join filter uses sparse host probe");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release host join filter lane");
  unlink(left_path);
  unlink(right_path);
}

static void host_group_keyed_expr_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_host_kgexpr_%ld.tsv",
           (long)getpid());
  FILE *file = fopen(path, "wb");
  expect(file != NULL, "open host keyed group expression fixture");
  if (file != NULL) {
    for (uint32_t row = 0; row < 1024; ++row)
      fprintf(file, "%u\t%u.00\t%u.00\t%u\n", 1u + row % 8u,
              (row * 7u) % 90u + 10u, row % 5u, row);
    expect(fclose(file) == 0, "close host keyed group expression fixture");
  }
  static aigen_rel_plan keyed_plan;
  memset(&keyed_plan, 0, sizeof keyed_plan);
  scan_table(&keyed_plan, 0, path, 4, 4);
  scan_col(&keyed_plan, 0, 0, "suppkey", AIGEN_REL_TYPE_I32, 0);
  scan_col(&keyed_plan, 0, 1, "price", AIGEN_REL_TYPE_DEC2, 1);
  scan_col(&keyed_plan, 0, 2, "discount", AIGEN_REL_TYPE_DEC2, 2);
  scan_col(&keyed_plan, 0, 3, "qty", AIGEN_REL_TYPE_I32, 3);
  aigen_rel_node *filter = &keyed_plan.node[1];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      &keyed_plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&keyed_plan, 0),
      aigen_rel_expr_const_i64(&keyed_plan, 1));
  aigen_rel_node *group = &keyed_plan.node[2];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 1;
  group->u.group.group_count = 1;
  group->u.group.group_key[0] = aigen_rel_expr_column(&keyed_plan, 0);
  group->u.group.aggregate_count = 1;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[0].expr = aigen_rel_expr_binary(
      &keyed_plan, AIGEN_REL_EXPR_MUL,
      aigen_rel_expr_column(&keyed_plan, 1),
      aigen_rel_expr_binary(
          &keyed_plan, AIGEN_REL_EXPR_SUB,
          aigen_rel_expr_const_i64(&keyed_plan, 100),
          aigen_rel_expr_column(&keyed_plan, 2)));
  group->u.group.aggregate[0].result_type = AIGEN_REL_TYPE_DEC4;
  group->u.group.aggregate[0].name = "revenue";
  aigen_rel_node *topn = &keyed_plan.node[3];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 2;
  topn->u.topn.key_count = 1;
  topn->u.topn.key_column[0] = 1;
  topn->u.topn.limit = UINT32_MAX;
  aigen_rel_node *right = &keyed_plan.node[4];
  memset(right, 0, sizeof(*right));
  right->kind = AIGEN_REL_NODE_SCAN;
  right->u.scan.path = path;
  right->u.scan.table_name = "fixture_right";
  right->u.scan.field_count = 4;
  right->u.scan.column_count = 1;
  scan_col(&keyed_plan, 4, 0, "suppkey", AIGEN_REL_TYPE_I32, 0);
  aigen_rel_node *join = &keyed_plan.node[5];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_INNER;
  join->u.join.left = 2;
  join->u.join.right = 4;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&keyed_plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&keyed_plan, 0);
  join->u.join.map_count = 2;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 0;
  join->u.join.out_side[1] = 0;
  join->u.join.out_column[1] = 1;
  aigen_rel_node *extra = &keyed_plan.node[6];
  memset(extra, 0, sizeof(*extra));
  extra->kind = AIGEN_REL_NODE_FILTER;
  extra->u.filter.input = 0;
  extra->u.filter.predicate = aigen_rel_expr_binary(
      &keyed_plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&keyed_plan, 0),
      aigen_rel_expr_const_i64(&keyed_plan, 0));
  keyed_plan.node_count = 7;
  keyed_plan.root = 5;
  char error[512] = "";
  expect(aigen_rel_finalize(&keyed_plan, error, sizeof error),
         "finalize host keyed group expression plan");
  check_plan_against_reference(&keyed_plan,
                               "/tmp/aigen_rel_host_kgexpr_out", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&keyed_plan, 1, &lane, error, sizeof error),
         "prepare host keyed group expression lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &keyed_plan, &actual, &profile,
                                    error, sizeof error),
         "run host keyed group expression profile");
  expect(actual.table != NULL && actual.table->rows == 1024,
         "host keyed group expression rows");
  expect(profile.node[2].group_host == 1,
         "host keyed group expression host flag");
  expect(profile.node[2].group_domain == 1,
         "host keyed group expression dense domain");
  expect(actual.table != NULL &&
             actual.table->types[0] == AIGEN_REL_TYPE_I32 &&
             actual.table->types[1] == AIGEN_REL_TYPE_DEC4,
         "host keyed group expression output types");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release host keyed group expression lane");
  unlink(path);
}

static void host_group_expr_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_host_gexpr_%ld.tsv",
           (long)getpid());
  expect(write_file(path,
                    "x\t10.00\t0.04\t2\n"
                    "x\t20.00\t0.10\t3\n"
                    "y\t5.00\t0.00\t1\n"),
         "write host group expression fixture");
  static aigen_rel_plan expr_plan;
  memset(&expr_plan, 0, sizeof expr_plan);
  scan_table(&expr_plan, 0, path, 4, 4);
  scan_col(&expr_plan, 0, 0, "label", AIGEN_REL_TYPE_STR, 0);
  scan_col(&expr_plan, 0, 1, "price", AIGEN_REL_TYPE_DEC2, 1);
  scan_col(&expr_plan, 0, 2, "discount", AIGEN_REL_TYPE_DEC2, 2);
  scan_col(&expr_plan, 0, 3, "qty", AIGEN_REL_TYPE_I32, 3);
  aigen_rel_node *expr_group = &expr_plan.node[1];
  memset(expr_group, 0, sizeof(*expr_group));
  expr_group->kind = AIGEN_REL_NODE_GROUP;
  expr_group->u.group.input = 0;
  expr_group->u.group.group_count = 0;
  expr_group->u.group.aggregate_count = 6;
  expr_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  expr_group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  expr_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  expr_group->u.group.aggregate[1].expr =
      aigen_rel_expr_column(&expr_plan, 1);
  expr_group->u.group.aggregate[1].result_type = AIGEN_REL_TYPE_DEC2;
  expr_group->u.group.aggregate[2].kind = AIGEN_REL_AGG_SUM;
  expr_group->u.group.aggregate[2].expr = aigen_rel_expr_binary(
      &expr_plan, AIGEN_REL_EXPR_MUL,
      aigen_rel_expr_column(&expr_plan, 1),
      aigen_rel_expr_binary(
          &expr_plan, AIGEN_REL_EXPR_SUB,
          aigen_rel_expr_const_i64(&expr_plan, 100),
          aigen_rel_expr_column(&expr_plan, 2)));
  expr_group->u.group.aggregate[2].result_type = AIGEN_REL_TYPE_DEC4;
  expr_group->u.group.aggregate[3].kind = AIGEN_REL_AGG_SUM;
  expr_group->u.group.aggregate[3].expr = aigen_rel_expr_binary(
      &expr_plan, AIGEN_REL_EXPR_MUL,
      aigen_rel_expr_column(&expr_plan, 1),
      aigen_rel_expr_column(&expr_plan, 3));
  expr_group->u.group.aggregate[3].result_type = AIGEN_REL_TYPE_DEC4;
  expr_group->u.group.aggregate[4].kind = AIGEN_REL_AGG_SUM;
  expr_group->u.group.aggregate[4].expr =
      aigen_rel_expr_const_i64(&expr_plan, 5);
  expr_group->u.group.aggregate[4].result_type = AIGEN_REL_TYPE_I64;
  expr_group->u.group.aggregate[5].kind = AIGEN_REL_AGG_SUM;
  expr_group->u.group.aggregate[5].expr = aigen_rel_expr_binary(
      &expr_plan, AIGEN_REL_EXPR_MUL,
      aigen_rel_expr_binary(
          &expr_plan, AIGEN_REL_EXPR_SUB,
          aigen_rel_expr_const_i64(&expr_plan, 100),
          aigen_rel_expr_column(&expr_plan, 2)),
      aigen_rel_expr_column(&expr_plan, 1));
  expr_group->u.group.aggregate[5].result_type = AIGEN_REL_TYPE_DEC4;
  expr_plan.node_count = 2;
  expr_plan.root = 1;
  char error[512] = "";
  expect(aigen_rel_finalize(&expr_plan, error, sizeof error),
         "finalize host group expression plan");
  check_plan_against_reference(&expr_plan, "/tmp/aigen_rel_host_gexpr_out",
                               NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&expr_plan, 1, &lane, error, sizeof error),
         "prepare host group expression lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &expr_plan, &actual, &profile,
                                    error, sizeof error),
         "run host group expression profile");
  expect(actual.table != NULL && actual.table->rows == 1 &&
             profile.node[1].group_host == 1,
         "host group expression profile marks host kernel");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release host group expression lane");

  static aigen_rel_plan const_plan;
  memset(&const_plan, 0, sizeof const_plan);
  scan_table(&const_plan, 0, path, 4, 4);
  scan_col(&const_plan, 0, 0, "label", AIGEN_REL_TYPE_STR, 0);
  scan_col(&const_plan, 0, 1, "price", AIGEN_REL_TYPE_DEC2, 1);
  scan_col(&const_plan, 0, 2, "discount", AIGEN_REL_TYPE_DEC2, 2);
  scan_col(&const_plan, 0, 3, "qty", AIGEN_REL_TYPE_I32, 3);
  aigen_rel_node *const_group = &const_plan.node[1];
  memset(const_group, 0, sizeof(*const_group));
  const_group->kind = AIGEN_REL_NODE_GROUP;
  const_group->u.group.input = 0;
  const_group->u.group.group_count = 1;
  const_group->u.group.group_key[0] =
      aigen_rel_expr_const_i64(&const_plan, 0);
  const_group->u.group.aggregate_count = 2;
  const_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  const_group->u.group.aggregate[0].expr =
      aigen_rel_expr_column(&const_plan, 1);
  const_group->u.group.aggregate[0].result_type = AIGEN_REL_TYPE_DEC2;
  const_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_COUNT;
  const_group->u.group.aggregate[1].expr = AIGEN_REL_INVALID;
  const_plan.node_count = 2;
  const_plan.root = 1;
  expect(aigen_rel_finalize(&const_plan, error, sizeof error),
         "finalize host const-key group plan");
  check_plan_against_reference(&const_plan, "/tmp/aigen_rel_host_gconst_out",
                               NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&const_plan, 1, &lane, error, sizeof error),
         "prepare host const-key group lane");
  expect(aigen_rel_lane_run_profile(lane, &const_plan, &actual, &profile,
                                    error, sizeof error),
         "run host const-key group profile");
  expect(actual.table != NULL && actual.table->rows == 1 &&
             profile.node[1].group_host == 1,
         "host const-key group profile marks host kernel");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release host const-key group lane");
  static aigen_rel_plan str_plan;
  memset(&str_plan, 0, sizeof str_plan);
  scan_table(&str_plan, 0, path, 4, 4);
  scan_col(&str_plan, 0, 0, "label", AIGEN_REL_TYPE_STR, 0);
  scan_col(&str_plan, 0, 1, "price", AIGEN_REL_TYPE_DEC2, 1);
  scan_col(&str_plan, 0, 2, "discount", AIGEN_REL_TYPE_DEC2, 2);
  scan_col(&str_plan, 0, 3, "qty", AIGEN_REL_TYPE_I32, 3);
  uint32_t eqx = aigen_rel_expr_binary(
      &str_plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_column(&str_plan, 0),
      aigen_rel_expr_const_str(&str_plan, "x", 1));
  uint32_t eqz = aigen_rel_expr_binary(
      &str_plan, AIGEN_REL_EXPR_EQ,
      aigen_rel_expr_column(&str_plan, 0),
      aigen_rel_expr_const_str(&str_plan, "z", 1));
  uint32_t any_str =
      aigen_rel_expr_binary(&str_plan, AIGEN_REL_EXPR_OR, eqx, eqz);
  uint32_t not_str =
      aigen_rel_expr_unary(&str_plan, AIGEN_REL_EXPR_NOT, any_str);
  aigen_rel_node *str_group = &str_plan.node[1];
  memset(str_group, 0, sizeof(*str_group));
  str_group->kind = AIGEN_REL_NODE_GROUP;
  str_group->u.group.input = 0;
  str_group->u.group.group_count = 1;
  str_group->u.group.group_key[0] = aigen_rel_expr_column(&str_plan, 0);
  str_group->u.group.aggregate_count = 2;
  str_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  str_group->u.group.aggregate[0].expr = any_str;
  str_group->u.group.aggregate[0].result_type = AIGEN_REL_TYPE_I64;
  str_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  str_group->u.group.aggregate[1].expr = not_str;
  str_group->u.group.aggregate[1].result_type = AIGEN_REL_TYPE_I64;
  str_plan.node_count = 2;
  str_plan.root = 1;
  expect(aigen_rel_finalize(&str_plan, error, sizeof error),
         "finalize host string group expression plan");
  check_plan_against_reference(&str_plan, "/tmp/aigen_rel_host_gexpr_str_out",
                               NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&str_plan, 1, &lane, error, sizeof error),
         "prepare host string group expression lane");
  expect(aigen_rel_lane_run_profile(lane, &str_plan, &actual, &profile,
                                    error, sizeof error),
         "run host string group expression profile");
  expect(actual.table != NULL && actual.table->rows == 2 &&
             profile.node[1].group_host == 1,
         "host string group expression profile marks host kernel");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release host string group expression lane");
  static aigen_rel_plan like_plan;
  memset(&like_plan, 0, sizeof like_plan);
  scan_table(&like_plan, 0, path, 4, 4);
  scan_col(&like_plan, 0, 0, "label", AIGEN_REL_TYPE_STR, 0);
  scan_col(&like_plan, 0, 1, "price", AIGEN_REL_TYPE_DEC2, 1);
  scan_col(&like_plan, 0, 2, "discount", AIGEN_REL_TYPE_DEC2, 2);
  scan_col(&like_plan, 0, 3, "qty", AIGEN_REL_TYPE_I32, 3);
  uint32_t like_expr = aigen_rel_expr_binary(
      &like_plan, AIGEN_REL_EXPR_STR_LIKE,
      aigen_rel_expr_column(&like_plan, 0),
      aigen_rel_expr_const_str(&like_plan, "%x%", 3));
  uint32_t diff_mul = aigen_rel_expr_binary(
      &like_plan, AIGEN_REL_EXPR_MUL,
      aigen_rel_expr_column(&like_plan, 1),
      aigen_rel_expr_binary(
          &like_plan, AIGEN_REL_EXPR_SUB,
          aigen_rel_expr_const_i64(&like_plan, 100),
          aigen_rel_expr_column(&like_plan, 2)));
  aigen_rel_node *like_group = &like_plan.node[1];
  memset(like_group, 0, sizeof(*like_group));
  like_group->kind = AIGEN_REL_NODE_GROUP;
  like_group->u.group.input = 0;
  like_group->u.group.group_count = 0;
  like_group->u.group.aggregate_count = 1;
  like_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  like_group->u.group.aggregate[0].expr = aigen_rel_expr_binary(
      &like_plan, AIGEN_REL_EXPR_MUL, like_expr, diff_mul);
  like_group->u.group.aggregate[0].result_type = AIGEN_REL_TYPE_DEC4;
  like_plan.node_count = 2;
  like_plan.root = 1;
  expect(aigen_rel_finalize(&like_plan, error, sizeof error),
         "finalize host like group expression plan");
  check_plan_against_reference(&like_plan, "/tmp/aigen_rel_host_gexpr_like_out",
                               NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&like_plan, 1, &lane, error, sizeof error),
         "prepare host like group expression lane");
  expect(aigen_rel_lane_run_profile(lane, &like_plan, &actual, &profile,
                                    error, sizeof error),
         "run host like group expression profile");
  expect(actual.table != NULL && actual.table->rows == 1 &&
             profile.node[1].group_host == 1,
         "host like group expression profile marks host kernel");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release host like group expression lane");
  unlink(path);
}

static void host_group_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_host_group_%ld.tsv",
           (long)getpid());
  FILE *file = fopen(path, "wb");
  expect(file != NULL, "open host group fixture");
  if (file != NULL) {
    for (uint32_t row = 0; row < 4096; ++row)
      fprintf(file, "g%02u\t%u\t%u\n", row % 20u, row % 7u,
              (row * 17u) % 1000u);
    expect(fclose(file) == 0, "close host group fixture");
  }
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, path, 3, 3);
  scan_col(&plan, 0, 0, "label", AIGEN_REL_TYPE_STR, 0);
  scan_col(&plan, 0, 1, "bucket", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  aigen_rel_node *filter = &plan.node[1];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 0;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&plan, 1),
      aigen_rel_expr_const_i64(&plan, 2));
  aigen_rel_node *group = &plan.node[2];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 1;
  group->u.group.group_count = 2;
  group->u.group.group_key[0] = aigen_rel_expr_column(&plan, 0);
  group->u.group.group_key[1] = aigen_rel_expr_column(&plan, 1);
  group->u.group.aggregate_count = 4;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[1].expr = aigen_rel_expr_column(&plan, 2);
  group->u.group.aggregate[2].kind = AIGEN_REL_AGG_MIN;
  group->u.group.aggregate[2].expr = aigen_rel_expr_column(&plan, 2);
  group->u.group.aggregate[3].kind = AIGEN_REL_AGG_MAX;
  group->u.group.aggregate[3].expr = aigen_rel_expr_column(&plan, 2);
  plan.node_count = 3;
  plan.root = 2;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize host group plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_host_group_out", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare host group lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run host group profile");
  expect(actual.table != NULL && actual.table->rows == 100,
         "host group output rows");
  expect(profile.node[2].kind == AIGEN_REL_NODE_GROUP &&
             profile.node[2].group_host == 1 &&
             profile.node[2].output_rows == 100,
         "host group profile marks host kernel");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof(release_error)),
         "release host group lane");
  unlink(path);
}

static void host_single_group_fixture(void) {
  char dense_path[128], sorted_path[128];
  snprintf(dense_path, sizeof dense_path, "/tmp/aigen_rel_hsg_dense_%ld.tsv",
           (long)getpid());
  snprintf(sorted_path, sizeof sorted_path, "/tmp/aigen_rel_hsg_sorted_%ld.tsv",
           (long)getpid());
  FILE *file = fopen(dense_path, "wb");
  expect(file != NULL, "open host single dense group fixture");
  if (file != NULL) {
    for (uint32_t row = 0; row < 2048; ++row)
      fprintf(file, "%u\t%lld\n", row % 16u, (long long)(row * 3u));
    expect(fclose(file) == 0, "close host single dense group fixture");
  }
  write_file(sorted_path,
             "10\t5\t1.00\n"
             "10\t3\t2.50\n"
             "10\t8\t4.00\n"
             "20\t4\t5.00\n"
             "20\t4\t6.50\n"
             "20\t7\t7.00\n"
             "30\t9\t8.50\n");
  static aigen_rel_plan dense;
  memset(&dense, 0, sizeof dense);
  scan_table(&dense, 0, dense_path, 2, 2);
  scan_col(&dense, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&dense, 0, 1, "val", AIGEN_REL_TYPE_I64, 1);
  aigen_rel_node *dense_filter = &dense.node[1];
  memset(dense_filter, 0, sizeof(*dense_filter));
  dense_filter->kind = AIGEN_REL_NODE_FILTER;
  dense_filter->u.filter.input = 0;
  dense_filter->u.filter.predicate = aigen_rel_expr_binary(
      &dense, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&dense, 1),
      aigen_rel_expr_const_i64(&dense, 100));
  aigen_rel_node *dense_group = &dense.node[2];
  memset(dense_group, 0, sizeof(*dense_group));
  dense_group->kind = AIGEN_REL_NODE_GROUP;
  dense_group->u.group.input = 1;
  dense_group->u.group.group_count = 1;
  dense_group->u.group.group_key[0] = aigen_rel_expr_column(&dense, 0);
  dense_group->u.group.aggregate_count = 2;
  dense_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  dense_group->u.group.aggregate[0].expr = aigen_rel_expr_column(&dense, 1);
  dense_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_COUNT;
  dense_group->u.group.aggregate[1].expr = AIGEN_REL_INVALID;
  dense.node_count = 3;
  dense.root = 2;
  char error[512] = "";
  expect(aigen_rel_finalize(&dense, error, sizeof error),
         "finalize host single dense group plan");
  check_plan_against_reference(&dense, "/tmp/aigen_rel_hsg_dense", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&dense, 1, &lane, error, sizeof error),
         "prepare host single dense group lane");
  aigen_rel_result actual;
  aigen_rel_profile profile;
  expect(aigen_rel_lane_run_profile(lane, &dense, &actual, &profile, error,
                                    sizeof error),
         "run host single dense group profile");
  expect(actual.table != NULL && actual.table->rows == 16 &&
             profile.node[2].group_host == 1 &&
             profile.node[2].group_domain == 1,
         "host single dense group profile uses domain host kernel");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release host single dense group lane");

  static aigen_rel_plan sorted;
  memset(&sorted, 0, sizeof sorted);
  scan_table(&sorted, 0, sorted_path, 3, 3);
  scan_col(&sorted, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&sorted, 0, 1, "arg", AIGEN_REL_TYPE_I32, 1);
  scan_col(&sorted, 0, 2, "amount", AIGEN_REL_TYPE_DEC2, 2);
  aigen_rel_node *sorted_filter = &sorted.node[1];
  memset(sorted_filter, 0, sizeof(*sorted_filter));
  sorted_filter->kind = AIGEN_REL_NODE_FILTER;
  sorted_filter->u.filter.input = 0;
  sorted_filter->u.filter.predicate = aigen_rel_expr_binary(
      &sorted, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&sorted, 1),
      aigen_rel_expr_const_i64(&sorted, 4));
  aigen_rel_node *count_group = &sorted.node[2];
  memset(count_group, 0, sizeof(*count_group));
  count_group->kind = AIGEN_REL_NODE_GROUP;
  count_group->u.group.input = 1;
  count_group->u.group.group_count = 1;
  count_group->u.group.group_key[0] = aigen_rel_expr_column(&sorted, 0);
  count_group->u.group.aggregate_count = 3;
  count_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  count_group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  count_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_MIN;
  count_group->u.group.aggregate[1].expr = aigen_rel_expr_column(&sorted, 1);
  count_group->u.group.aggregate[2].kind = AIGEN_REL_AGG_MAX;
  count_group->u.group.aggregate[2].expr = aigen_rel_expr_column(&sorted, 1);
  sorted.node_count = 3;
  sorted.root = 2;
  expect(aigen_rel_finalize(&sorted, error, sizeof error),
         "finalize host single sorted group plan");
  check_plan_against_reference(&sorted, "/tmp/aigen_rel_hsg_sorted",
                               "10\t2\t5\t8\n"
                               "20\t3\t4\t7\n"
                               "30\t1\t9\t9\n");
  lane = NULL;
  expect(aigen_rel_lane_prepare(&sorted, 1, &lane, error, sizeof error),
         "prepare host single sorted group lane");
  expect(aigen_rel_lane_run_profile(lane, &sorted, &actual, &profile, error,
                                    sizeof error),
         "run host single sorted group profile");
  expect(actual.table != NULL && actual.table->rows == 3 &&
             profile.node[2].group_host == 1 &&
             profile.node[2].mode == 1,
         "host single sorted group profile uses sorted host kernel");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release host single sorted group lane");

  static aigen_rel_plan minmax;
  memset(&minmax, 0, sizeof minmax);
  scan_table(&minmax, 0, sorted_path, 3, 3);
  scan_col(&minmax, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&minmax, 0, 1, "arg", AIGEN_REL_TYPE_I32, 1);
  scan_col(&minmax, 0, 2, "amount", AIGEN_REL_TYPE_DEC2, 2);
  aigen_rel_node *minmax_group = &minmax.node[1];
  memset(minmax_group, 0, sizeof(*minmax_group));
  minmax_group->kind = AIGEN_REL_NODE_GROUP;
  minmax_group->u.group.input = 0;
  minmax_group->u.group.group_count = 1;
  minmax_group->u.group.group_key[0] = aigen_rel_expr_column(&minmax, 0);
  minmax_group->u.group.aggregate_count = 2;
  minmax_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_MIN;
  minmax_group->u.group.aggregate[0].expr = aigen_rel_expr_column(&minmax, 1);
  minmax_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_MAX;
  minmax_group->u.group.aggregate[1].expr = aigen_rel_expr_column(&minmax, 1);
  minmax.node_count = 2;
  minmax.root = 1;
  expect(aigen_rel_finalize(&minmax, error, sizeof error),
         "finalize host single minmax group plan");
  check_plan_against_reference(&minmax, "/tmp/aigen_rel_hsg_minmax",
                               "10\t3\t8\n"
                               "20\t4\t7\n"
                               "30\t9\t9\n");

  static aigen_rel_plan sum;
  memset(&sum, 0, sizeof sum);
  scan_table(&sum, 0, sorted_path, 3, 3);
  scan_col(&sum, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&sum, 0, 1, "arg", AIGEN_REL_TYPE_I32, 1);
  scan_col(&sum, 0, 2, "amount", AIGEN_REL_TYPE_DEC2, 2);
  aigen_rel_node *sum_group = &sum.node[1];
  memset(sum_group, 0, sizeof(*sum_group));
  sum_group->kind = AIGEN_REL_NODE_GROUP;
  sum_group->u.group.input = 0;
  sum_group->u.group.group_count = 1;
  sum_group->u.group.group_key[0] = aigen_rel_expr_column(&sum, 0);
  sum_group->u.group.aggregate_count = 1;
  sum_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  sum_group->u.group.aggregate[0].expr = aigen_rel_expr_column(&sum, 2);
  sum_group->u.group.aggregate[0].result_type = AIGEN_REL_TYPE_DEC2;
  sum.node_count = 2;
  sum.root = 1;
  expect(aigen_rel_finalize(&sum, error, sizeof error),
         "finalize host single sum group plan");
  check_plan_against_reference(&sum, "/tmp/aigen_rel_hsg_sum",
                               "10\t7.50\n"
                               "20\t18.50\n"
                               "30\t8.50\n");

  static aigen_rel_plan filtered_minmax;
  memset(&filtered_minmax, 0, sizeof filtered_minmax);
  scan_table(&filtered_minmax, 0, sorted_path, 3, 3);
  scan_col(&filtered_minmax, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&filtered_minmax, 0, 1, "arg", AIGEN_REL_TYPE_I32, 1);
  scan_col(&filtered_minmax, 0, 2, "amount", AIGEN_REL_TYPE_DEC2, 2);
  aigen_rel_node *filtered_minmax_filter = &filtered_minmax.node[1];
  memset(filtered_minmax_filter, 0, sizeof(*filtered_minmax_filter));
  filtered_minmax_filter->kind = AIGEN_REL_NODE_FILTER;
  filtered_minmax_filter->u.filter.input = 0;
  filtered_minmax_filter->u.filter.predicate = aigen_rel_expr_binary(
      &filtered_minmax, AIGEN_REL_EXPR_GE,
      aigen_rel_expr_column(&filtered_minmax, 1),
      aigen_rel_expr_const_i64(&filtered_minmax, 4));
  aigen_rel_node *filtered_minmax_group = &filtered_minmax.node[2];
  memset(filtered_minmax_group, 0, sizeof(*filtered_minmax_group));
  filtered_minmax_group->kind = AIGEN_REL_NODE_GROUP;
  filtered_minmax_group->u.group.input = 1;
  filtered_minmax_group->u.group.group_count = 1;
  filtered_minmax_group->u.group.group_key[0] =
      aigen_rel_expr_column(&filtered_minmax, 0);
  filtered_minmax_group->u.group.aggregate_count = 2;
  filtered_minmax_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_MIN;
  filtered_minmax_group->u.group.aggregate[0].expr =
      aigen_rel_expr_column(&filtered_minmax, 1);
  filtered_minmax_group->u.group.aggregate[1].kind = AIGEN_REL_AGG_MAX;
  filtered_minmax_group->u.group.aggregate[1].expr =
      aigen_rel_expr_column(&filtered_minmax, 1);
  filtered_minmax.node_count = 3;
  filtered_minmax.root = 2;
  expect(aigen_rel_finalize(&filtered_minmax, error, sizeof error),
         "finalize filtered sorted minmax group plan");
  check_plan_against_reference(&filtered_minmax,
                               "/tmp/aigen_rel_hsg_minmax_filter",
                               "10\t5\t8\n"
                               "20\t4\t7\n"
                               "30\t9\t9\n");

  static aigen_rel_plan filtered_sum;
  memset(&filtered_sum, 0, sizeof filtered_sum);
  scan_table(&filtered_sum, 0, sorted_path, 3, 3);
  scan_col(&filtered_sum, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&filtered_sum, 0, 1, "arg", AIGEN_REL_TYPE_I32, 1);
  scan_col(&filtered_sum, 0, 2, "amount", AIGEN_REL_TYPE_DEC2, 2);
  aigen_rel_node *filtered_sum_filter = &filtered_sum.node[1];
  memset(filtered_sum_filter, 0, sizeof(*filtered_sum_filter));
  filtered_sum_filter->kind = AIGEN_REL_NODE_FILTER;
  filtered_sum_filter->u.filter.input = 0;
  filtered_sum_filter->u.filter.predicate = aigen_rel_expr_binary(
      &filtered_sum, AIGEN_REL_EXPR_GE,
      aigen_rel_expr_column(&filtered_sum, 1),
      aigen_rel_expr_const_i64(&filtered_sum, 4));
  aigen_rel_node *filtered_sum_group = &filtered_sum.node[2];
  memset(filtered_sum_group, 0, sizeof(*filtered_sum_group));
  filtered_sum_group->kind = AIGEN_REL_NODE_GROUP;
  filtered_sum_group->u.group.input = 1;
  filtered_sum_group->u.group.group_count = 1;
  filtered_sum_group->u.group.group_key[0] =
      aigen_rel_expr_column(&filtered_sum, 0);
  filtered_sum_group->u.group.aggregate_count = 1;
  filtered_sum_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  filtered_sum_group->u.group.aggregate[0].expr =
      aigen_rel_expr_column(&filtered_sum, 2);
  filtered_sum_group->u.group.aggregate[0].result_type =
      AIGEN_REL_TYPE_DEC2;
  filtered_sum.node_count = 3;
  filtered_sum.root = 2;
  expect(aigen_rel_finalize(&filtered_sum, error, sizeof error),
         "finalize filtered sorted sum group plan");
  check_plan_against_reference(&filtered_sum,
                               "/tmp/aigen_rel_hsg_sum_filter",
                               "10\t5.00\n"
                               "20\t18.50\n"
                               "30\t8.50\n");

  static aigen_rel_plan dense_count;
  memset(&dense_count, 0, sizeof dense_count);
  scan_table(&dense_count, 0, dense_path, 2, 2);
  scan_col(&dense_count, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&dense_count, 0, 1, "val", AIGEN_REL_TYPE_I64, 1);
  aigen_rel_node *dense_count_filter = &dense_count.node[1];
  memset(dense_count_filter, 0, sizeof(*dense_count_filter));
  dense_count_filter->kind = AIGEN_REL_NODE_FILTER;
  dense_count_filter->u.filter.input = 0;
  dense_count_filter->u.filter.predicate = aigen_rel_expr_binary(
      &dense_count, AIGEN_REL_EXPR_GE,
      aigen_rel_expr_column(&dense_count, 1),
      aigen_rel_expr_const_i64(&dense_count, 100));
  aigen_rel_node *dense_count_group = &dense_count.node[2];
  memset(dense_count_group, 0, sizeof(*dense_count_group));
  dense_count_group->kind = AIGEN_REL_NODE_GROUP;
  dense_count_group->u.group.input = 1;
  dense_count_group->u.group.group_count = 1;
  dense_count_group->u.group.group_key[0] =
      aigen_rel_expr_column(&dense_count, 0);
  dense_count_group->u.group.aggregate_count = 1;
  dense_count_group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  dense_count_group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  dense_count.node_count = 3;
  dense_count.root = 2;
  expect(aigen_rel_finalize(&dense_count, error, sizeof error),
         "finalize dense count group plan");
  check_plan_against_reference(&dense_count, "/tmp/aigen_rel_hsg_dense_count",
                               NULL);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&dense_count, 1, &lane, error, sizeof error),
         "prepare dense count group lane");
  expect(aigen_rel_lane_run_profile(lane, &dense_count, &actual, &profile,
                                    error, sizeof error),
         "run dense count group profile");
  expect(actual.table != NULL && actual.table->rows == 16 &&
             profile.node[2].group_host == 1 &&
             profile.node[2].group_domain == 1,
         "dense count group profile uses direct domain host kernel");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release dense count group lane");
  unlink(dense_path);
  unlink(sorted_path);
}

static void build_flow_group_plan(aigen_rel_plan *plan, const char *path) {
  memset(plan, 0, sizeof(*plan));
  scan_table(plan, 0, path, 6, 6);
  scan_col(plan, 0, 0, "flag_a", AIGEN_REL_TYPE_STR, 0);
  scan_col(plan, 0, 1, "flag_b", AIGEN_REL_TYPE_STR, 1);
  scan_col(plan, 0, 2, "quantity", AIGEN_REL_TYPE_DEC2, 2);
  scan_col(plan, 0, 3, "price", AIGEN_REL_TYPE_DEC2, 3);
  scan_col(plan, 0, 4, "discount", AIGEN_REL_TYPE_DEC2, 4);
  scan_col(plan, 0, 5, "tax", AIGEN_REL_TYPE_DEC2, 5);
  aigen_rel_node *group = &plan->node[1];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 0;
  group->u.group.group_count = 2;
  group->u.group.group_key[0] = aigen_rel_expr_column(plan, 0);
  group->u.group.group_key[1] = aigen_rel_expr_column(plan, 1);
  group->u.group.aggregate_count = 6;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  group->u.group.aggregate[0].name = "count";
  group->u.group.aggregate[0].result_type = AIGEN_REL_TYPE_I64;
  group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[1].expr = aigen_rel_expr_column(plan, 2);
  group->u.group.aggregate[1].name = "sum_qty";
  group->u.group.aggregate[1].result_type = AIGEN_REL_TYPE_DEC2;
  group->u.group.aggregate[2].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[2].expr = aigen_rel_expr_column(plan, 3);
  group->u.group.aggregate[2].name = "sum_price";
  group->u.group.aggregate[2].result_type = AIGEN_REL_TYPE_DEC2;
  uint32_t one_minus_discount = aigen_rel_expr_binary(
      plan, AIGEN_REL_EXPR_SUB, aigen_rel_expr_const_i64(plan, 100),
      aigen_rel_expr_column(plan, 4));
  uint32_t disc_price = aigen_rel_expr_binary(
      plan, AIGEN_REL_EXPR_MUL, aigen_rel_expr_column(plan, 3),
      one_minus_discount);
  group->u.group.aggregate[3].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[3].expr = disc_price;
  group->u.group.aggregate[3].name = "sum_disc_price";
  group->u.group.aggregate[3].result_type = AIGEN_REL_TYPE_DEC4;
  uint32_t one_plus_tax = aigen_rel_expr_binary(
      plan, AIGEN_REL_EXPR_ADD, aigen_rel_expr_const_i64(plan, 100),
      aigen_rel_expr_column(plan, 5));
  uint32_t charge = aigen_rel_expr_binary(
      plan, AIGEN_REL_EXPR_MUL, disc_price, one_plus_tax);
  group->u.group.aggregate[4].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[4].expr = charge;
  group->u.group.aggregate[4].name = "sum_charge";
  group->u.group.aggregate[4].result_type = AIGEN_REL_TYPE_DEC6;
  group->u.group.aggregate[5].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[5].expr = aigen_rel_expr_column(plan, 4);
  group->u.group.aggregate[5].name = "sum_discount";
  group->u.group.aggregate[5].result_type = AIGEN_REL_TYPE_DEC2;
  aigen_rel_node *project = &plan->node[2];
  memset(project, 0, sizeof(*project));
  project->kind = AIGEN_REL_NODE_PROJECT;
  project->u.project.input = 1;
  project->u.project.count = 8;
  for (uint32_t column = 0; column < 8; ++column)
    project->u.project.expr[column] = aigen_rel_expr_column(plan, column);
  aigen_rel_node *topn = &plan->node[3];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 2;
  topn->u.topn.key_count = 2;
  topn->u.topn.key_column[0] = 0;
  topn->u.topn.key_column[1] = 1;
  topn->u.topn.limit = UINT32_MAX;
  plan->node_count = 4;
  plan->root = 3;
}

static void q16_chain_host_only_fixture(void) {
  char directory[128];
  snprintf(directory, sizeof directory, "/tmp/aigen_rel_q16_%ld",
           (long)getpid());
  mkdir(directory, 0700);
  char part_path[200];
  char supplier_path[200];
  char partsupp_path[200];
  snprintf(part_path, sizeof part_path, "%s/part.tsv", directory);
  snprintf(supplier_path, sizeof supplier_path, "%s/supplier.tsv", directory);
  snprintf(partsupp_path, sizeof partsupp_path, "%s/partsupp.tsv", directory);
  FILE *part = fopen(part_path, "wb");
  FILE *supplier = fopen(supplier_path, "wb");
  FILE *partsupp = fopen(partsupp_path, "wb");
  expect(part && supplier && partsupp, "q16 host-only fixture files");
  if (part && supplier && partsupp) {
    for (int row = 1; row <= 2100; ++row) {
      fprintf(part, "%d\tBrand#11\t%s\t%s\n", row,
              row % 7 ? "STANDARD BRASS" : "MEDIUM POLISHED STEEL",
              row % 2 ? "49" : "14");
      fprintf(partsupp, "%d\t1\n", row);
    }
    fputs("1\tnormal\n", supplier);
  }
  if (part)
    fclose(part);
  if (supplier)
    fclose(supplier);
  if (partsupp)
    fclose(partsupp);
  static aigen_rel_plan plan;
  char error[512] = "";
  expect(aigen_rel_q16_plan(&plan, directory, error, sizeof error),
         "q16 host-only chain plan finalize");
  char prefix[160];
  snprintf(prefix, sizeof prefix, "%s/q16", directory);
  check_plan_against_reference(
      &plan, prefix,
      "Brand#11\tSTANDARD BRASS\t14\t1\n"
      "Brand#11\tSTANDARD BRASS\t49\t1\n");
  unlink(part_path);
  unlink(supplier_path);
  unlink(partsupp_path);
  rmdir(directory);
}

static void q19_host_filter_fixture(void) {
  char directory[128];
  snprintf(directory, sizeof directory, "/tmp/aigen_rel_q19_%ld",
           (long)getpid());
  mkdir(directory, 0700);
  char part_path[200];
  char lineitem_path[200];
  snprintf(part_path, sizeof part_path, "%s/part.tsv", directory);
  snprintf(lineitem_path, sizeof lineitem_path, "%s/lineitem.tsv", directory);
  FILE *part = fopen(part_path, "wb");
  FILE *lineitem = fopen(lineitem_path, "wb");
  expect(part && lineitem, "q19 host filter fixture files");
  if (part && lineitem) {
    static const char *brands[4] = {"Brand#12", "Brand#23", "Brand#34",
                                    "Brand#45"};
    static const char *containers[4] = {"SM CASE", "MED BOX", "LG PACK",
                                        "JUMBO PKG"};
    static const int sizes[4] = {3, 7, 12, 20};
    for (int row = 1; row <= 200; ++row) {
      int slot = row % 4;
      fprintf(part, "%d\t%s\t%d\t%s\n", row, brands[slot], sizes[slot],
              containers[slot]);
    }
    static const char *modes[3] = {"AIR", "TRUCK", "AIR REG"};
    static const char *instructs[2] = {"DELIVER IN PERSON", "COLLECT COD"};
    static const char *quantities[3] = {"5.00", "15.00", "25.00"};
    for (int row = 0; row < 4200; ++row) {
      int partkey = row % 200 + 1;
      fprintf(lineitem, "%d\t%s\t100.00\t0.05\t%s\t%s\n", partkey,
              quantities[row % 3], modes[row % 3],
              instructs[row % 2]);
    }
  }
  if (part)
    fclose(part);
  if (lineitem)
    fclose(lineitem);
  static aigen_rel_plan plan;
  char error[512] = "";
  expect(aigen_rel_q19_plan(&plan, directory, error, sizeof error),
         "q19 host filter plan finalize");
  char prefix[160];
  snprintf(prefix, sizeof prefix, "%s/q19", directory);
  check_plan_against_reference(&plan, prefix, NULL);
  unlink(part_path);
  unlink(lineitem_path);
  rmdir(directory);
}

static void host_filter_dnf_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_dnf_%ld.tsv", (long)getpid());
  write_file(path,
             "1\t10\t100\talpha\n"
             "2\t20\t200\tbeta\n"
             "3\t30\t150\talpine\n"
             "4\t40\t50\tgamma\n"
             "5\t50\t500\tabcdefghijklmnopqrstuvwxyz\n");
  char error[512] = "";

  static aigen_rel_plan plan_a;
  memset(&plan_a, 0, sizeof plan_a);
  scan_table(&plan_a, 0, path, 4, 4);
  scan_col(&plan_a, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan_a, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan_a, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&plan_a, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  uint32_t name_col = aigen_rel_expr_column(&plan_a, 3);
  uint32_t id_col = aigen_rel_expr_column(&plan_a, 0);
  uint32_t alpha = aigen_rel_expr_const_str(&plan_a, "alpha", 5);
  uint32_t alpha_ne =
      aigen_rel_expr_binary(&plan_a, AIGEN_REL_EXPR_NE, alpha, name_col);
  uint32_t two = aigen_rel_expr_const_i64(&plan_a, 2);
  uint32_t id_gt = aigen_rel_expr_binary(&plan_a, AIGEN_REL_EXPR_GT, id_col,
                                         two);
  uint32_t not_gt =
      aigen_rel_expr_unary(&plan_a, AIGEN_REL_EXPR_NOT, id_gt);
  uint32_t beta = aigen_rel_expr_const_str(&plan_a, "beta", 4);
  uint32_t beta_eq =
      aigen_rel_expr_binary(&plan_a, AIGEN_REL_EXPR_EQ, name_col, beta);
  uint32_t left = aigen_rel_expr_binary(&plan_a, AIGEN_REL_EXPR_AND, alpha_ne,
                                        not_gt);
  aigen_rel_node *filter_a = &plan_a.node[1];
  memset(filter_a, 0, sizeof(*filter_a));
  filter_a->kind = AIGEN_REL_NODE_FILTER;
  filter_a->u.filter.input = 0;
  filter_a->u.filter.predicate =
      aigen_rel_expr_binary(&plan_a, AIGEN_REL_EXPR_AND, left, beta_eq);
  plan_a.node_count = 2;
  plan_a.root = 1;
  expect(aigen_rel_finalize(&plan_a, error, sizeof error),
         "finalize dnf plan a");
  check_plan_against_reference(&plan_a, "/tmp/aigen_rel_dnf_a",
                               "2\t20\t200\tbeta\n");

  static aigen_rel_plan plan_b;
  memset(&plan_b, 0, sizeof plan_b);
  scan_table(&plan_b, 0, path, 4, 4);
  scan_col(&plan_b, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan_b, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan_b, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&plan_b, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  uint32_t bname = aigen_rel_expr_column(&plan_b, 3);
  uint32_t bid = aigen_rel_expr_column(&plan_b, 0);
  uint32_t gamma = aigen_rel_expr_const_str(&plan_b, "gamma", 5);
  uint32_t gamma_eq =
      aigen_rel_expr_binary(&plan_b, AIGEN_REL_EXPR_EQ, bname, gamma);
  uint32_t not_gamma =
      aigen_rel_expr_unary(&plan_b, AIGEN_REL_EXPR_NOT, gamma_eq);
  uint32_t not_not_gamma =
      aigen_rel_expr_unary(&plan_b, AIGEN_REL_EXPR_NOT, not_gamma);
  uint32_t four = aigen_rel_expr_const_i64(&plan_b, 4);
  uint32_t id_lt = aigen_rel_expr_binary(&plan_b, AIGEN_REL_EXPR_LT, bid,
                                         four);
  uint32_t not_lt =
      aigen_rel_expr_unary(&plan_b, AIGEN_REL_EXPR_NOT, id_lt);
  aigen_rel_node *filter_b = &plan_b.node[1];
  memset(filter_b, 0, sizeof(*filter_b));
  filter_b->kind = AIGEN_REL_NODE_FILTER;
  filter_b->u.filter.input = 0;
  filter_b->u.filter.predicate = aigen_rel_expr_binary(
      &plan_b, AIGEN_REL_EXPR_AND, not_not_gamma, not_lt);
  plan_b.node_count = 2;
  plan_b.root = 1;
  expect(aigen_rel_finalize(&plan_b, error, sizeof error),
         "finalize dnf plan b");
  check_plan_against_reference(&plan_b, "/tmp/aigen_rel_dnf_b",
                               "4\t40\t50\tgamma\n");

  static aigen_rel_plan plan_c;
  memset(&plan_c, 0, sizeof plan_c);
  scan_table(&plan_c, 0, path, 4, 4);
  scan_col(&plan_c, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan_c, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan_c, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&plan_c, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  uint32_t cid = aigen_rel_expr_column(&plan_c, 0);
  uint32_t cname = aigen_rel_expr_column(&plan_c, 3);
  uint32_t v500 = aigen_rel_expr_const_i64(&plan_c, 500);
  uint32_t v1000 = aigen_rel_expr_const_i64(&plan_c, 1000);
  uint32_t v1 = aigen_rel_expr_const_i64(&plan_c, 1);
  uint32_t eq500 =
      aigen_rel_expr_binary(&plan_c, AIGEN_REL_EXPR_EQ, cid, v500);
  uint32_t eq1000 =
      aigen_rel_expr_binary(&plan_c, AIGEN_REL_EXPR_EQ, cid, v1000);
  uint32_t eq1 = aigen_rel_expr_binary(&plan_c, AIGEN_REL_EXPR_EQ, cid, v1);
  uint32_t in_list =
      aigen_rel_expr_binary(&plan_c, AIGEN_REL_EXPR_OR, eq500, eq1000);
  in_list = aigen_rel_expr_binary(&plan_c, AIGEN_REL_EXPR_OR, in_list, eq1);
  uint32_t calpha = aigen_rel_expr_const_str(&plan_c, "alpha", 5);
  uint32_t name_alpha =
      aigen_rel_expr_binary(&plan_c, AIGEN_REL_EXPR_EQ, cname, calpha);
  aigen_rel_node *filter_c = &plan_c.node[1];
  memset(filter_c, 0, sizeof(*filter_c));
  filter_c->kind = AIGEN_REL_NODE_FILTER;
  filter_c->u.filter.input = 0;
  filter_c->u.filter.predicate =
      aigen_rel_expr_binary(&plan_c, AIGEN_REL_EXPR_AND, in_list, name_alpha);
  plan_c.node_count = 2;
  plan_c.root = 1;
  expect(aigen_rel_finalize(&plan_c, error, sizeof error),
         "finalize dnf plan c");
  check_plan_against_reference(&plan_c, "/tmp/aigen_rel_dnf_c",
                               "1\t10\t100\talpha\n");

  static aigen_rel_plan plan_d;
  memset(&plan_d, 0, sizeof plan_d);
  scan_table(&plan_d, 0, path, 4, 4);
  scan_col(&plan_d, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan_d, 0, 1, "grp", AIGEN_REL_TYPE_I32, 1);
  scan_col(&plan_d, 0, 2, "val", AIGEN_REL_TYPE_I64, 2);
  scan_col(&plan_d, 0, 3, "name", AIGEN_REL_TYPE_STR, 3);
  uint32_t dname = aigen_rel_expr_column(&plan_d, 3);
  uint32_t long_a = aigen_rel_expr_const_str(
      &plan_d, "abcdefghijklmnopqrstuvwxyz", 26);
  uint32_t long_b = aigen_rel_expr_const_str(
      &plan_d, "abcdefghijklmnopqrstuvwxyz", 26);
  uint32_t eq_long_a =
      aigen_rel_expr_binary(&plan_d, AIGEN_REL_EXPR_EQ, dname, long_a);
  uint32_t eq_long_b =
      aigen_rel_expr_binary(&plan_d, AIGEN_REL_EXPR_EQ, dname, long_b);
  aigen_rel_node *filter_d = &plan_d.node[1];
  memset(filter_d, 0, sizeof(*filter_d));
  filter_d->kind = AIGEN_REL_NODE_FILTER;
  filter_d->u.filter.input = 0;
  filter_d->u.filter.predicate = aigen_rel_expr_binary(
      &plan_d, AIGEN_REL_EXPR_AND, eq_long_a, eq_long_b);
  plan_d.node_count = 2;
  plan_d.root = 1;
  expect(aigen_rel_finalize(&plan_d, error, sizeof error),
         "finalize dnf plan d");
  check_plan_against_reference(
      &plan_d, "/tmp/aigen_rel_dnf_d",
      "5\t50\t500\tabcdefghijklmnopqrstuvwxyz\n");
  unlink(path);
}

static void host_filter_string_conj_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_strconj_%ld.tsv",
           (long)getpid());
  write_file(path,
             "1\talpha\tabcdefgh\n"
             "2\tbeta\tabcdefgh\n"
             "3\talpha\tzzzzzzzz\n"
             "4\tgamma\tabcdefgh\n"
             "5\tbeta\tabcdefghijklmnop\n"
             "6\talpha\tabcdefghijklmnop\n"
             "7\tbeta\tother\n");
  char error[512] = "";
  static aigen_rel_plan plan_a;
  memset(&plan_a, 0, sizeof plan_a);
  scan_table(&plan_a, 0, path, 3, 3);
  scan_col(&plan_a, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan_a, 0, 1, "name", AIGEN_REL_TYPE_STR, 1);
  scan_col(&plan_a, 0, 2, "tag", AIGEN_REL_TYPE_STR, 2);
  uint32_t name_col = aigen_rel_expr_column(&plan_a, 1);
  uint32_t tag_col = aigen_rel_expr_column(&plan_a, 2);
  uint32_t alpha = aigen_rel_expr_const_str(&plan_a, "alpha", 5);
  uint32_t beta = aigen_rel_expr_const_str(&plan_a, "beta", 4);
  uint32_t alpha_eq =
      aigen_rel_expr_binary(&plan_a, AIGEN_REL_EXPR_EQ, name_col, alpha);
  uint32_t beta_eq =
      aigen_rel_expr_binary(&plan_a, AIGEN_REL_EXPR_EQ, name_col, beta);
  uint32_t names =
      aigen_rel_expr_binary(&plan_a, AIGEN_REL_EXPR_OR, alpha_eq, beta_eq);
  uint32_t short_tag = aigen_rel_expr_const_str(&plan_a, "abcdefgh", 8);
  uint32_t tag_eq =
      aigen_rel_expr_binary(&plan_a, AIGEN_REL_EXPR_EQ, tag_col, short_tag);
  aigen_rel_node *filter_a = &plan_a.node[1];
  memset(filter_a, 0, sizeof(*filter_a));
  filter_a->kind = AIGEN_REL_NODE_FILTER;
  filter_a->u.filter.input = 0;
  filter_a->u.filter.predicate =
      aigen_rel_expr_binary(&plan_a, AIGEN_REL_EXPR_AND, names, tag_eq);
  plan_a.node_count = 2;
  plan_a.root = 1;
  expect(aigen_rel_finalize(&plan_a, error, sizeof error),
         "finalize string conj plan a");
  check_plan_against_reference(&plan_a, "/tmp/aigen_rel_strconj_a",
                               "1\talpha\tabcdefgh\n"
                               "2\tbeta\tabcdefgh\n");

  static aigen_rel_plan plan_b;
  memset(&plan_b, 0, sizeof plan_b);
  scan_table(&plan_b, 0, path, 3, 3);
  scan_col(&plan_b, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan_b, 0, 1, "name", AIGEN_REL_TYPE_STR, 1);
  scan_col(&plan_b, 0, 2, "tag", AIGEN_REL_TYPE_STR, 2);
  uint32_t bname = aigen_rel_expr_column(&plan_b, 1);
  uint32_t btag = aigen_rel_expr_column(&plan_b, 2);
  uint32_t balpha = aigen_rel_expr_const_str(&plan_b, "alpha", 5);
  uint32_t bbeta = aigen_rel_expr_const_str(&plan_b, "beta", 4);
  uint32_t ba =
      aigen_rel_expr_binary(&plan_b, AIGEN_REL_EXPR_EQ, bname, balpha);
  uint32_t bb =
      aigen_rel_expr_binary(&plan_b, AIGEN_REL_EXPR_EQ, bname, bbeta);
  uint32_t bnames =
      aigen_rel_expr_binary(&plan_b, AIGEN_REL_EXPR_OR, ba, bb);
  uint32_t long_tag =
      aigen_rel_expr_const_str(&plan_b, "abcdefghijklmnop", 16);
  uint32_t btag_eq =
      aigen_rel_expr_binary(&plan_b, AIGEN_REL_EXPR_EQ, btag, long_tag);
  aigen_rel_node *filter_b = &plan_b.node[1];
  memset(filter_b, 0, sizeof(*filter_b));
  filter_b->kind = AIGEN_REL_NODE_FILTER;
  filter_b->u.filter.input = 0;
  filter_b->u.filter.predicate =
      aigen_rel_expr_binary(&plan_b, AIGEN_REL_EXPR_AND, bnames, btag_eq);
  plan_b.node_count = 2;
  plan_b.root = 1;
  expect(aigen_rel_finalize(&plan_b, error, sizeof error),
         "finalize string conj plan b");
  check_plan_against_reference(&plan_b, "/tmp/aigen_rel_strconj_b",
                               "5\tbeta\tabcdefghijklmnop\n"
                               "6\talpha\tabcdefghijklmnop\n");

  static aigen_rel_plan plan_c;
  memset(&plan_c, 0, sizeof plan_c);
  scan_table(&plan_c, 0, path, 3, 3);
  scan_col(&plan_c, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan_c, 0, 1, "name", AIGEN_REL_TYPE_STR, 1);
  scan_col(&plan_c, 0, 2, "tag", AIGEN_REL_TYPE_STR, 2);
  uint32_t cname = aigen_rel_expr_column(&plan_c, 1);
  uint32_t ctag = aigen_rel_expr_column(&plan_c, 2);
  uint32_t calpha = aigen_rel_expr_const_str(&plan_c, "alpha", 5);
  uint32_t cshort = aigen_rel_expr_const_str(&plan_c, "abcdefgh", 8);
  uint32_t cname_eq =
      aigen_rel_expr_binary(&plan_c, AIGEN_REL_EXPR_EQ, cname, calpha);
  uint32_t ctag_eq =
      aigen_rel_expr_binary(&plan_c, AIGEN_REL_EXPR_EQ, ctag, cshort);
  aigen_rel_node *filter_c = &plan_c.node[1];
  memset(filter_c, 0, sizeof(*filter_c));
  filter_c->kind = AIGEN_REL_NODE_FILTER;
  filter_c->u.filter.input = 0;
  filter_c->u.filter.predicate = aigen_rel_expr_binary(
      &plan_c, AIGEN_REL_EXPR_AND, cname_eq, ctag_eq);
  plan_c.node_count = 2;
  plan_c.root = 1;
  expect(aigen_rel_finalize(&plan_c, error, sizeof error),
         "finalize string conj plan c");
  check_plan_against_reference(&plan_c, "/tmp/aigen_rel_strconj_c",
                               "1\talpha\tabcdefgh\n");

  static aigen_rel_plan plan_d;
  memset(&plan_d, 0, sizeof plan_d);
  scan_table(&plan_d, 0, path, 3, 3);
  scan_col(&plan_d, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan_d, 0, 1, "name", AIGEN_REL_TYPE_STR, 1);
  scan_col(&plan_d, 0, 2, "tag", AIGEN_REL_TYPE_STR, 2);
  uint32_t dname = aigen_rel_expr_column(&plan_d, 1);
  uint32_t dtag = aigen_rel_expr_column(&plan_d, 2);
  uint32_t dalpha = aigen_rel_expr_const_str(&plan_d, "alpha", 5);
  uint32_t dtag0 = aigen_rel_expr_const_str(&plan_d, "abcdefgh", 8);
  uint32_t dtag1 = aigen_rel_expr_const_str(&plan_d, "zzzzzzzz", 8);
  uint32_t dname_eq =
      aigen_rel_expr_binary(&plan_d, AIGEN_REL_EXPR_EQ, dname, dalpha);
  uint32_t dtag_eq0 =
      aigen_rel_expr_binary(&plan_d, AIGEN_REL_EXPR_EQ, dtag, dtag0);
  uint32_t dtag_eq1 =
      aigen_rel_expr_binary(&plan_d, AIGEN_REL_EXPR_EQ, dtag, dtag1);
  uint32_t dtags =
      aigen_rel_expr_binary(&plan_d, AIGEN_REL_EXPR_OR, dtag_eq0, dtag_eq1);
  aigen_rel_node *filter_d = &plan_d.node[1];
  memset(filter_d, 0, sizeof(*filter_d));
  filter_d->kind = AIGEN_REL_NODE_FILTER;
  filter_d->u.filter.input = 0;
  filter_d->u.filter.predicate = aigen_rel_expr_binary(
      &plan_d, AIGEN_REL_EXPR_AND, dname_eq, dtags);
  plan_d.node_count = 2;
  plan_d.root = 1;
  expect(aigen_rel_finalize(&plan_d, error, sizeof error),
         "finalize string conj plan d");
  check_plan_against_reference(&plan_d, "/tmp/aigen_rel_strconj_d",
                               "1\talpha\tabcdefgh\n"
                               "3\talpha\tzzzzzzzz\n");

  static aigen_rel_plan plan_e;
  memset(&plan_e, 0, sizeof plan_e);
  scan_table(&plan_e, 0, path, 3, 3);
  scan_col(&plan_e, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan_e, 0, 1, "name", AIGEN_REL_TYPE_STR, 1);
  scan_col(&plan_e, 0, 2, "tag", AIGEN_REL_TYPE_STR, 2);
  uint32_t ename = aigen_rel_expr_column(&plan_e, 1);
  uint32_t etag = aigen_rel_expr_column(&plan_e, 2);
  uint32_t elalpha = aigen_rel_expr_const_str(&plan_e, "alpha", 5);
  uint32_t elong =
      aigen_rel_expr_const_str(&plan_e, "abcdefghijklmnop", 16);
  uint32_t ename_eq =
      aigen_rel_expr_binary(&plan_e, AIGEN_REL_EXPR_EQ, ename, elalpha);
  uint32_t etag_eq =
      aigen_rel_expr_binary(&plan_e, AIGEN_REL_EXPR_EQ, etag, elong);
  aigen_rel_node *filter_e = &plan_e.node[1];
  memset(filter_e, 0, sizeof(*filter_e));
  filter_e->kind = AIGEN_REL_NODE_FILTER;
  filter_e->u.filter.input = 0;
  filter_e->u.filter.predicate = aigen_rel_expr_binary(
      &plan_e, AIGEN_REL_EXPR_AND, etag_eq, ename_eq);
  plan_e.node_count = 2;
  plan_e.root = 1;
  expect(aigen_rel_finalize(&plan_e, error, sizeof error),
         "finalize string conj plan e");
  check_plan_against_reference(&plan_e, "/tmp/aigen_rel_strconj_e",
                               "6\talpha\tabcdefghijklmnop\n");
  unlink(path);
}

static void flow_group_bridge_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_flow_group_%ld.tsv",
           (long)getpid());
  FILE *file = fopen(path, "wb");
  expect(file != NULL, "flow group fixture file");
  if (!file)
    return;
  static const char *first[] = {"A", "N", "R"};
  static const char *second[] = {"F", "O"};
  for (uint32_t row = 0; row < 2999; ++row) {
    fprintf(file, "%s\t%s\t%d.00\t%d.%02d\t0.%02d\t0.%02d\n",
            first[row % 3], second[(row / 3) % 2], (int)(row % 50) + 1,
            (int)(row % 1000) + 1, (int)(row % 100), (int)(row % 11),
            (int)(row % 3));
  }
  fprintf(file, "R\tO\t3.00\t-100.00\t0.05\t0.02\n");
  expect(fclose(file) == 0, "flow group fixture close");

  static aigen_rel_plan plan;
  build_flow_group_plan(&plan, path);
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "flow group plan finalize");
  aigen_rel_result reference;
  expect(aigen_rel_run_reference(&plan, &reference, error, sizeof error),
         "flow group reference");
  expect(reference.table != NULL && reference.table->rows == 6,
         "flow group reference rows");
  uint64_t reference_digest = aigen_rel_digest(reference.table);
  aigen_rel_result_free(&reference);

  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "flow group lane prepare");
  aigen_rel_result actual;
  memset(&actual, 0, sizeof(actual));
  aigen_rel_profile profile;
  memset(&profile, 0, sizeof(profile));
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "flow group lane run");
  expect(actual.table != NULL && actual.table->rows == 6 &&
             aigen_rel_digest(actual.table) == reference_digest,
         "flow group bridge exact oracle");
  aigen_rel_flow_bridge_stats stats;
  aigen_rel_lane_flow_bridge_stats(lane, &stats);
  expect(stats.attempts == 1 && stats.used == 1 && stats.fallbacks == 0 &&
             stats.encoded_rows == 3000,
         "flow group bridge handled the tiled chain");
  expect(profile.node[1].group_flow_bridge == 1,
         "flow group profile marks bridge");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "flow group lane release");
  unlink(path);

  snprintf(path, sizeof path, "/tmp/aigen_rel_flow_small_%ld.tsv",
           (long)getpid());
  file = fopen(path, "wb");
  expect(file != NULL, "flow small fixture file");
  if (!file)
    return;
  for (int row = 0; row < 12; ++row) {
    fprintf(file, "%s\t%s\t%d.00\t%d.%02d\t0.05\t0.02\n",
            row % 2 ? "A" : "N", row % 3 ? "F" : "O", row + 1, 100 + row,
            row % 100);
  }
  expect(fclose(file) == 0, "flow small fixture close");
  static aigen_rel_plan small;
  build_flow_group_plan(&small, path);
  expect(aigen_rel_finalize(&small, error, sizeof error),
         "flow small plan finalize");
  aigen_rel_result small_reference;
  expect(aigen_rel_run_reference(&small, &small_reference, error,
                                 sizeof error),
         "flow small reference");
  uint64_t small_digest = aigen_rel_digest(small_reference.table);
  aigen_rel_result_free(&small_reference);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&small, 1, &lane, error, sizeof error),
         "flow small lane prepare");
  memset(&actual, 0, sizeof(actual));
  memset(&profile, 0, sizeof(profile));
  expect(aigen_rel_lane_run_profile(lane, &small, &actual, &profile, error,
                                    sizeof error),
         "flow small lane run");
  expect(actual.table != NULL && aigen_rel_digest(actual.table) == small_digest,
         "flow whole-table bridge exact oracle");
  aigen_rel_lane_flow_bridge_stats(lane, &stats);
  expect(stats.used == 1 && stats.fallbacks == 0 && stats.encoded_rows == 12 &&
             profile.node[1].group_flow_bridge == 1,
         "flow whole-table bridge handled small chain");

  struct lane_flow_group_bridge *rejected = (void *)1;
  aigen_rel_plan bad = small;
  aigen_rel_flow_bridge_stats discarded;
  expect(!aigen_rel_flow_group_prepare(NULL, 0, lane->engine, &rejected, NULL,
                                       0) &&
             rejected == NULL,
         "flow bridge prepare null plan");
  expect(!aigen_rel_flow_group_prepare(&small, 1, NULL, &rejected, NULL, 0) &&
             rejected == NULL,
         "flow bridge prepare null engine");
  expect(!aigen_rel_flow_group_prepare(&small, 99, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge prepare bad node");
  bad = small;
  bad.node[1].kind = AIGEN_REL_NODE_FILTER;
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects non-group node");
  bad = small;
  bad.node[1].u.group.input = 99;
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects bad input index");
  bad = small;
  bad.node[1].u.group.group_count = 0;
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects empty group keys");
  bad = small;
  bad.node[1].u.group.aggregate_count = 0;
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects empty aggregate list");
  bad = small;
  bad.node[1].u.group.group_key[0] = 999;
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects bad key expression");
  bad = small;
  bad.node[1].u.group.group_key[1] = bad.node[1].u.group.group_key[0];
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects duplicate key");
  bad = small;
  bad.node[1].out_types[2] = AIGEN_REL_TYPE_I32;
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects narrow aggregate output");
  bad = small;
  bad.node[1].u.group.aggregate[0].kind = AIGEN_REL_AGG_MIN;
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects unsupported aggregate kind");
  bad = small;
  bad.node[0].out_types[2] = AIGEN_REL_TYPE_I32;
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects narrow input column");
  bad = small;
  bad.expr[bad.node[1].u.group.aggregate[3].expr].left = 999;
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects bad expression child");
  bad = small;
  bad.expr[bad.node[1].u.group.aggregate[1].expr].column = 999;
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects bad expression column");
  bad = small;
  uint32_t five = aigen_rel_expr_const_i64(&bad, 5);
  uint32_t discount = aigen_rel_expr_column(&bad, 4);
  bad.node[1].u.group.aggregate[1].expr = aigen_rel_expr_binary(
      &bad, AIGEN_REL_EXPR_SUB, five, discount);
  expect(!aigen_rel_flow_group_prepare(&bad, 1, lane->engine, &rejected,
                                       NULL, 0),
         "flow bridge rejects underflowing dummy expression");

  aigen_rel_flow_group_stats(lane->flow_group, NULL);
  aigen_rel_flow_group_stats(NULL, &discarded);
  expect(!aigen_rel_flow_group_stream_init(NULL, 1),
         "flow stream init rejects null bridge");
  expect(!aigen_rel_flow_group_stream_init(lane->flow_group, 99),
         "flow stream init rejects wrong node");
  aigen_flow_io flow_io;
  memset(&flow_io, 0, sizeof(flow_io));
  expect(aigen_rel_flow_group_stream_init(lane->flow_group, 1),
         "flow stream init accepts node");
  expect(!aigen_rel_flow_group_stream_apply(NULL, &small, 1, NULL, NULL, NULL,
                                            NULL, 1, &flow_io, NULL, 0),
         "flow stream apply rejects null bridge");
  expect(aigen_rel_flow_group_stream_apply(lane->flow_group, &small, 1, NULL,
                                           NULL, NULL, NULL, 0, &flow_io,
                                           NULL, 0),
         "flow stream apply skips empty tile");
  expect(!aigen_rel_flow_group_stream_apply(
             lane->flow_group, &small, 1, NULL, NULL, NULL, NULL,
             AIGEN_FLOW_BATCH + 1u, &flow_io, NULL, 0),
         "flow stream apply rejects oversized tile");
  expect(!aigen_rel_flow_group_stream_finish(NULL, &small, 1, &flow_io, NULL,
                                             NULL, 0),
         "flow stream finish rejects null bridge");
  expect(aigen_rel_flow_group_stream_init(lane->flow_group, 1),
         "flow stream reinit for empty finish");
  aigen_rel_table empty_table;
  memset(&empty_table, 0, sizeof(empty_table));
  expect(!aigen_rel_flow_group_stream_finish(lane->flow_group, &small, 1,
                                             &flow_io, &empty_table, NULL, 0),
         "flow stream finish falls back on empty stream");
  expect(aigen_rel_flow_group_stream_init(lane->flow_group, 1),
         "flow stream reinit for invalid group");
  const void *columns[16] = {0};
  const char *bases[16] = {0};
  expect(!aigen_rel_flow_group_stream_apply(
             lane->flow_group, &small, 1, small.node[0].out_types, columns,
             bases, NULL, 1, &flow_io, NULL, 0),
         "flow stream apply rejects missing column");
  expect(aigen_rel_flow_group_stream_init(lane->flow_group, 1),
         "flow stream reinit for type mismatch");
  aigen_raw_slice slices[2] = {{0, 1}, {0, 1}};
  int64_t numbers[4] = {100, 1000, 5, 2};
  columns[0] = &slices[0];
  columns[1] = &slices[1];
  bases[0] = "A";
  bases[1] = "F";
  for (int index = 0; index < 4; ++index)
    columns[2 + index] = &numbers[index];
  aigen_rel_type bad_types[6];
  memcpy(bad_types, small.node[0].out_types, sizeof(bad_types));
  bad_types[2] = AIGEN_REL_TYPE_I32;
  expect(!aigen_rel_flow_group_stream_apply(
             lane->flow_group, &small, 1, bad_types, columns, bases, NULL, 1,
             &flow_io, NULL, 0),
         "flow stream apply rejects numeric type mismatch");
  expect(aigen_rel_flow_group_stream_init(lane->flow_group, 1),
         "flow stream reinit for base change");
  expect(aigen_rel_flow_group_stream_apply(
             lane->flow_group, &small, 1, small.node[0].out_types, columns,
             bases, NULL, 1, &flow_io, NULL, 0),
         "flow stream apply accepts single valid tile");
  bases[0] = "B";
  expect(!aigen_rel_flow_group_stream_apply(
             lane->flow_group, &small, 1, small.node[0].out_types, columns,
             bases, NULL, 1, &flow_io, NULL, 0),
         "flow stream apply rejects base change");
  aigen_rel_table huge;
  memset(&huge, 0, sizeof(huge));
  huge.rows = UINT64_MAX / 2u;
  expect(!aigen_rel_flow_group_run(NULL, &small, 1, &huge, &empty_table, NULL,
                                   0),
         "flow whole run rejects null bridge");
  expect(!aigen_rel_flow_group_run(lane->flow_group, &small, 1, &empty_table,
                                   &empty_table, NULL, 0),
         "flow whole run skips empty input");
  expect(!aigen_rel_flow_group_run(lane->flow_group, &small, 1, &huge,
                                   &empty_table, NULL, 0),
         "flow whole run rejects overflow rows");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "flow small lane release");
  unlink(path);

  snprintf(path, sizeof path, "/tmp/aigen_rel_flow_fallback_%ld.tsv",
           (long)getpid());
  file = fopen(path, "wb");
  expect(file != NULL, "flow fallback fixture file");
  if (!file)
    return;
  fprintf(file, "A\tF\t1.00\t10.00\t0.05\t0.02\n");
  fprintf(file, "B\tF\t2.00\t20.00\t0.05\t0.02\n");
  fprintf(file, "C\tF\t3.00\t30.00\t0.05\t0.02\n");
  fprintf(file, "D\tF\t4.00\t40.00\t0.05\t0.02\n");
  expect(fclose(file) == 0, "flow fallback fixture close");
  static aigen_rel_plan fallback;
  build_flow_group_plan(&fallback, path);
  expect(aigen_rel_finalize(&fallback, error, sizeof error),
         "flow fallback plan finalize");
  aigen_rel_result fallback_reference;
  expect(aigen_rel_run_reference(&fallback, &fallback_reference, error,
                                 sizeof error),
         "flow fallback reference");
  uint64_t fallback_digest = aigen_rel_digest(fallback_reference.table);
  aigen_rel_result_free(&fallback_reference);
  lane = NULL;
  expect(aigen_rel_lane_prepare(&fallback, 1, &lane, error, sizeof error),
         "flow fallback lane prepare");
  memset(&actual, 0, sizeof(actual));
  expect(aigen_rel_lane_run(lane, &fallback, &actual, error, sizeof error),
         "flow fallback lane run");
  expect(actual.table != NULL &&
             aigen_rel_digest(actual.table) == fallback_digest,
         "flow fallback keeps exact oracle");
  aigen_rel_lane_flow_bridge_stats(lane, &stats);
  expect(stats.fallbacks >= 1 && stats.used == 0,
         "flow bridge falls back on too many group values");
  aigen_rel_result_free(&actual);
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "flow fallback lane release");
  unlink(path);
}

static void build_flow_single_plan(aigen_rel_plan *plan, const char *path) {
  memset(plan, 0, sizeof(*plan));
  scan_table(plan, 0, path, 4, 4);
  scan_col(plan, 0, 0, "flag", AIGEN_REL_TYPE_STR, 0);
  scan_col(plan, 0, 1, "quantity", AIGEN_REL_TYPE_DEC2, 1);
  scan_col(plan, 0, 2, "price", AIGEN_REL_TYPE_DEC2, 2);
  scan_col(plan, 0, 3, "discount", AIGEN_REL_TYPE_DEC2, 3);
  aigen_rel_node *group = &plan->node[1];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 0;
  group->u.group.group_count = 1;
  group->u.group.group_key[0] = aigen_rel_expr_column(plan, 0);
  group->u.group.aggregate_count = 2;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[0].expr = aigen_rel_expr_column(plan, 1);
  group->u.group.aggregate[0].name = "quantity";
  group->u.group.aggregate[0].result_type = AIGEN_REL_TYPE_DEC2;
  uint32_t one_minus = aigen_rel_expr_binary(
      plan, AIGEN_REL_EXPR_SUB, aigen_rel_expr_const_i64(plan, 100),
      aigen_rel_expr_column(plan, 3));
  group->u.group.aggregate[1].kind = AIGEN_REL_AGG_SUM;
  group->u.group.aggregate[1].expr = aigen_rel_expr_binary(
      plan, AIGEN_REL_EXPR_MUL, aigen_rel_expr_column(plan, 2), one_minus);
  group->u.group.aggregate[1].name = "discount_price";
  group->u.group.aggregate[1].result_type = AIGEN_REL_TYPE_DEC4;
  aigen_rel_node *project = &plan->node[2];
  memset(project, 0, sizeof(*project));
  project->kind = AIGEN_REL_NODE_PROJECT;
  project->u.project.input = 1;
  project->u.project.count = 3;
  for (uint32_t column = 0; column < 3; ++column)
    project->u.project.expr[column] = aigen_rel_expr_column(plan, column);
  aigen_rel_node *topn = &plan->node[3];
  memset(topn, 0, sizeof(*topn));
  topn->kind = AIGEN_REL_NODE_TOPN;
  topn->u.topn.input = 2;
  topn->u.topn.key_count = 1;
  topn->u.topn.key_column[0] = 0;
  topn->u.topn.limit = UINT32_MAX;
  plan->node_count = 4;
  plan->root = 3;
}

static void flow_bridge_edges_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_flow_single_%ld.tsv",
           (long)getpid());
  FILE *file = fopen(path, "wb");
  expect(file != NULL, "flow single fixture file");
  if (!file)
    return;
  for (int row = 0; row < 12; ++row) {
    fprintf(file, "%s\t%d.00\t%d.%02d\t0.05\n", row % 2 ? "ALPHA" : "BETA",
            row + 1, 100 + row, row % 100);
  }
  expect(fclose(file) == 0, "flow single fixture close");
  static aigen_rel_plan plan;
  build_flow_single_plan(&plan, path);
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "flow single plan finalize");
  aigen_rel_result reference;
  expect(aigen_rel_run_reference(&plan, &reference, error, sizeof error),
         "flow single reference");
  uint64_t digest = aigen_rel_digest(reference.table);
  aigen_rel_result_free(&reference);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "flow single lane prepare");
  aigen_rel_result actual;
  memset(&actual, 0, sizeof(actual));
  aigen_rel_profile profile;
  memset(&profile, 0, sizeof(profile));
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "flow single lane run");
  expect(actual.table != NULL && aigen_rel_digest(actual.table) == digest,
         "flow single exact oracle");
  aigen_rel_flow_bridge_stats stats;
  aigen_rel_lane_flow_bridge_stats(lane, &stats);
  expect(stats.used == 1 && stats.fallbacks == 0 && stats.encoded_rows == 12,
         "flow single bridge hidden count path");
  expect(profile.node[1].group_flow_bridge == 1,
         "flow single profile marks bridge");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "flow single lane release");
  unlink(path);

  /* Flow layout API rejection and shared lane invalid-argument edges. */
  char flow_error[128] = {0};
  aigen_flow_fn aggregate = NULL;
  aigen_flow_fn finalize = NULL;
  expect(!aigen_flow_prepare_shared(NULL, NULL, NULL, FLOW_PACKED, &aggregate,
                                    &finalize, flow_error,
                                    sizeof flow_error) &&
             flow_error[0] != 0,
         "flow shared rejects null arguments");
  aigen_rel_lane *lane_again = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane_again, error, sizeof error),
         "flow single second prepare");
  aigen_flow_plan empty_plan;
  memset(&empty_plan, 0, sizeof(empty_plan));
  aigen_flow_data empty_data;
  memset(&empty_data, 0, sizeof(empty_data));
  flow_error[0] = 0;
  expect(!aigen_flow_prepare_shared(lane_again->engine, &empty_plan,
                                    &empty_data, FLOW_PACKED, &aggregate,
                                    &finalize, flow_error,
                                    sizeof flow_error),
         "flow shared rejects malformed plan");
  aigen_flow_plan tiny_plan;
  memset(&tiny_plan, 0, sizeof(tiny_plan));
  tiny_plan.nodes = 1;
  tiny_plan.sums = 1;
  tiny_plan.groups = 1;
  tiny_plan.node[0] = (aigen_flow_node){FLOW_CONST, 0, 0, 0};
  tiny_plan.sum[0] = 0;
  aigen_flow_layout bad_layout;
  memset(&bad_layout, 0, sizeof(bad_layout));
  bad_layout.width[0] = 3;
  expect(!aigen_flow_admit_layout(&tiny_plan, &empty_data, &bad_layout,
                                  flow_error, sizeof flow_error),
         "flow admit rejects invalid layout width");
  aigen_rel_lane_flow_bridge_stats(lane_again, NULL);
  expect(aigen_rel_lane_release(lane_again, release_error,
                                sizeof release_error),
         "flow single second release");
}


static void host_left_hash_fixture(void) {
  char right_path[128], left_path[128];
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_lh_right_%ld.tsv",
           (long)getpid());
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_lh_left_%ld.tsv",
           (long)getpid());
  FILE *right_file = fopen(right_path, "wb");
  expect(right_file != NULL, "open host left hash right fixture");
  if (right_file != NULL) {
    fputs("500000\t9\n1000000\t7\n", right_file);
    expect(fclose(right_file) == 0, "close host left hash right fixture");
  }
  FILE *left_file = fopen(left_path, "wb");
  expect(left_file != NULL, "open host left hash left fixture");
  if (left_file != NULL) {
    for (int row = 0; row < 100; ++row)
      fprintf(left_file, "%d\n", 1000000 - row * 100000);
    expect(fclose(left_file) == 0, "close host left hash left fixture");
  }
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, right_path, 2, 2);
  scan_col(&plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_table(&plan, 1, left_path, 1, 1);
  scan_col(&plan, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  aigen_rel_node *join = &plan.node[2];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_LEFT;
  join->u.join.left = 1;
  join->u.join.right = 0;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.map_count = 2;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 0;
  join->u.join.out_side[1] = 1;
  join->u.join.out_column[1] = 1;
  plan.node_count = 3;
  plan.root = 2;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize host left hash plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_lh", NULL);
  unlink(right_path);
  unlink(left_path);
}


static void jit_project_need_fixture(void) {
  char path[128];
  snprintf(path, sizeof path, "/tmp/aigen_rel_jitproj_%ld.tsv", (long)getpid());
  expect(write_file(path, "1\n"), "write jit project fixture");
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, path, 1, 1);
  scan_col(&plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  plan.node[0].out_count = 1;
  plan.node[0].out_types[0] = AIGEN_REL_TYPE_I32;
  uint32_t col = aigen_rel_expr_column(&plan, 0);
  uint32_t zero = aigen_rel_expr_const_i64(&plan, 0);
  uint32_t gt =
      aigen_rel_expr_binary(&plan, AIGEN_REL_EXPR_GT, col, zero);
  aigen_rel_node *project = &plan.node[1];
  memset(project, 0, sizeof(*project));
  project->kind = AIGEN_REL_NODE_PROJECT;
  project->u.project.input = 0;
  project->u.project.count = 1;
  project->u.project.expr[0] = gt;
  project->out_count = 1;
  project->out_types[0] = AIGEN_REL_TYPE_I64;
  plan.node_count = 2;
  plan.root = 1;
  char error[512] = "";
  aigen_rel_lane *lane = NULL;
  int prepared = aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error);
  if (prepared) {
    char release_error[256] = "";
    expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
           "release jit project lane");
  } else {
    expect(error[0] != 0, "jit project prepare reports error");
  }
  unlink(path);

  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, path, 1, 1);
  scan_col(&plan, 0, 0, "id", AIGEN_REL_TYPE_I32, 0);
  uint32_t host_col = aigen_rel_expr_column(&plan, 0);
  aigen_rel_node *host_project = &plan.node[1];
  memset(host_project, 0, sizeof(*host_project));
  host_project->kind = AIGEN_REL_NODE_PROJECT;
  host_project->u.project.input = 0;
  host_project->u.project.count = 1;
  host_project->u.project.expr[0] = host_col;
  plan.node_count = 2;
  plan.root = 1;
  char host_error[512] = "";
  expect(aigen_rel_finalize(&plan, host_error, sizeof host_error),
         "finalize host project plan");
  aigen_rel_lane *host_lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &host_lane, host_error,
                                sizeof host_error),
         "prepare host project lane");
  char host_release[256] = "";
  expect(aigen_rel_lane_release(host_lane, host_release, sizeof host_release),
         "release host project lane");
}

static void host_left_wide_selection_fixture(void) {
  char right_path[128], left_path[128];
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_lhw_right_%ld.tsv",
           (long)getpid());
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_lhw_left_%ld.tsv",
           (long)getpid());
  FILE *right_file = fopen(right_path, "wb");
  expect(right_file != NULL, "open wide left right fixture");
  if (right_file != NULL) {
    fputs("500000000.00\t9\n1000000000.00\t7\n", right_file);
    expect(fclose(right_file) == 0, "close wide left right fixture");
  }
  FILE *left_file = fopen(left_path, "wb");
  expect(left_file != NULL, "open wide left left fixture");
  if (left_file != NULL) {
    for (int row = 0; row < 100; ++row)
      fprintf(left_file, "%lld.00\t%d\n",
              (long long)(1000000000LL - (long long)row * 1000000LL),
              row % 10 == 0 ? 1 : 0);
    expect(fclose(left_file) == 0, "close wide left left fixture");
  }
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, right_path, 2, 2);
  scan_col(&plan, 0, 0, "key", AIGEN_REL_TYPE_DEC2, 0);
  scan_col(&plan, 0, 1, "val", AIGEN_REL_TYPE_I32, 1);
  scan_table(&plan, 1, left_path, 2, 2);
  scan_col(&plan, 1, 0, "key", AIGEN_REL_TYPE_DEC2, 0);
  scan_col(&plan, 1, 1, "keep", AIGEN_REL_TYPE_I32, 1);
  aigen_rel_node *filter = &plan.node[2];
  memset(filter, 0, sizeof(*filter));
  filter->kind = AIGEN_REL_NODE_FILTER;
  filter->u.filter.input = 1;
  filter->out_count = 2;
  filter->out_types[0] = AIGEN_REL_TYPE_DEC2;
  filter->out_types[1] = AIGEN_REL_TYPE_I32;
  filter->u.filter.predicate = aigen_rel_expr_binary(
      &plan, AIGEN_REL_EXPR_GE, aigen_rel_expr_column(&plan, 1),
      aigen_rel_expr_const_i64(&plan, 1));
  aigen_rel_node *join = &plan.node[3];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_LEFT;
  join->u.join.left = 2;
  join->u.join.right = 0;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.map_count = 2;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 0;
  join->u.join.out_side[1] = 1;
  join->u.join.out_column[1] = 1;
  join->out_count = 2;
  join->out_types[0] = AIGEN_REL_TYPE_DEC2;
  join->out_types[1] = AIGEN_REL_TYPE_I32;
  plan.node_count = 4;
  plan.root = 3;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize wide left selection plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_lhw", NULL);
  unlink(right_path);
  unlink(left_path);
}

static void host_join_2key_fixture(void) {
  char left_paths[2][128], right_paths[2][128];
  const char *left_rows[2] = {"1\t2\t10\t20\n1\t2\t11\t21\n2\t3\t12\t22\n9\t9\t13\t23\n",
                              "1\t2\n1\t2\n2\t3\n9\t9\n"};
  const char *right_rows[2] = {"1\t2\t100\t200\n2\t3\t300\t400\n5\t6\t500\t600\n",
                               "1\t2\t100\n2\t3\t300\n5\t6\t500\n"};
  for (int pass = 0; pass < 2; ++pass) {
    snprintf(left_paths[pass], sizeof left_paths[pass],
             "/tmp/aigen_rel_j2_left_%ld_%d.tsv", (long)getpid(), pass);
    snprintf(right_paths[pass], sizeof right_paths[pass],
             "/tmp/aigen_rel_j2_right_%ld_%d.tsv", (long)getpid(), pass);
    FILE *lf = fopen(left_paths[pass], "wb");
    FILE *rf = fopen(right_paths[pass], "wb");
    expect(lf != NULL && rf != NULL, "open two-key join fixtures");
    if (!lf || !rf) {
      if (lf)
        fclose(lf);
      if (rf)
        fclose(rf);
      return;
    }
    if (pass == 0) {
      for (int row = 0; row < 2048; ++row) {
        int kind = row % 4;
        if (kind == 0)
          fputs("1\t2\t10\t20\n", lf);
        else if (kind == 1)
          fputs("1\t2\t11\t21\n", lf);
        else if (kind == 2)
          fputs("2\t3\t12\t22\n", lf);
        else
          fputs("9\t9\t13\t23\n", lf);
      }
      fputs(right_rows[pass], rf);
    } else {
      fputs(left_rows[pass], lf);
      fputs(right_rows[pass], rf);
    }
    expect(fclose(lf) == 0 && fclose(rf) == 0,
           "close two-key join fixtures");
  }
  for (int pass = 0; pass < 2; ++pass) {
    uint32_t left_cols = pass == 0 ? 4u : 2u;
    uint32_t right_cols = pass == 0 ? 4u : 3u;
    static aigen_rel_plan plan;
    memset(&plan, 0, sizeof plan);
    scan_table(&plan, 0, left_paths[pass], left_cols, left_cols);
    scan_table(&plan, 1, right_paths[pass], right_cols, right_cols);
    for (uint32_t c = 0; c < left_cols; ++c) {
      char name[16];
      snprintf(name, sizeof name, "c%u", c);
      scan_col(&plan, 0, c, name, AIGEN_REL_TYPE_I32, (uint16_t)c);
    }
    for (uint32_t c = 0; c < right_cols; ++c) {
      char name[16];
      snprintf(name, sizeof name, "c%u", c);
      scan_col(&plan, 1, c, name, AIGEN_REL_TYPE_I32, (uint16_t)c);
    }
    aigen_rel_node *join = &plan.node[2];
    memset(join, 0, sizeof(*join));
    join->kind = AIGEN_REL_NODE_JOIN;
    join->u.join.kind = AIGEN_REL_JOIN_INNER;
    join->u.join.left = 0;
    join->u.join.right = 1;
    join->u.join.key_count = 2;
    join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
    join->u.join.left_key[1] = aigen_rel_expr_column(&plan, 1);
    join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
    join->u.join.right_key[1] = aigen_rel_expr_column(&plan, 1);
    uint32_t out_cols = pass == 0 ? 4u : 3u;
    join->u.join.map_count = out_cols;
    join->out_count = out_cols;
    for (uint32_t c = 0; c < out_cols; ++c) {
      if (c < 2u) {
        join->u.join.out_side[c] = 0;
        join->u.join.out_column[c] = c;
      } else if (c == 2u) {
        join->u.join.out_side[c] = 1;
        join->u.join.out_column[c] = 2;
      } else {
        join->u.join.out_side[c] = 0;
        join->u.join.out_column[c] = 3;
      }
      join->out_types[c] = AIGEN_REL_TYPE_I32;
    }
    plan.node_count = 3;
    plan.root = 2;
    char error[512] = "";
    expect(aigen_rel_finalize(&plan, error, sizeof error),
           "finalize two-key join plan");
    char out_path[128];
    snprintf(out_path, sizeof out_path, "/tmp/aigen_rel_j2_out_%ld_%d",
             (long)getpid(), pass);
    check_plan_against_reference(&plan, out_path, NULL);
    aigen_rel_lane *lane = NULL;
    expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
           "prepare two-key join lane");
    aigen_rel_result actual;
    memset(&actual, 0, sizeof actual);
    aigen_rel_profile profile;
    memset(&profile, 0, sizeof profile);
    expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                      sizeof error),
           "run two-key join lane");
    expect(actual.table != NULL &&
               actual.table->rows == (pass == 0 ? 1536u : 3u) &&
               profile.node[2].join_host_probe == 1,
           "two-key join host probe profile");
    aigen_rel_result_free(&actual);
    char release_error[256] = "";
    expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
           "release two-key join lane");
  }
  for (int pass = 0; pass < 2; ++pass) {
    unlink(left_paths[pass]);
    unlink(right_paths[pass]);
  }
}

static void dense_sorted_inner4_fixture(void) {
  char left_path[128], right_paths[2][128];
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_dense_left_%ld.tsv",
           (long)getpid());
  for (int pass = 0; pass < 2; ++pass) {
    snprintf(right_paths[pass], sizeof right_paths[pass],
             "/tmp/aigen_rel_dense_right_%ld_%d.tsv", (long)getpid(), pass);
    FILE *rf = fopen(right_paths[pass], "wb");
    expect(rf != NULL, "open dense sorted join right fixture");
    if (!rf)
      return;
    for (int key = 1; key <= 512; ++key) {
      int emitted = key;
      if (pass == 1 && key == 1)
        emitted = 2;
      else if (pass == 1 && key == 2)
        emitted = 1;
      for (int copy = 0; copy < 4; ++copy)
        fprintf(rf, "%d\t%d\n", emitted, key * 10 + copy);
    }
    expect(fclose(rf) == 0, "close dense sorted join right fixture");
  }
  FILE *lf = fopen(left_path, "wb");
  expect(lf != NULL, "open dense sorted join left fixture");
  if (!lf)
    return;
  for (int row = 0; row < 1500; ++row) {
    int key = row % 512 + 1;
    fprintf(lf, "%d\tBrand#%02d\tTYPE%d\t%d\n", key, key % 50, key % 25,
            row % 100);
  }
  expect(fclose(lf) == 0, "close dense sorted join left fixture");
  for (int pass = 0; pass < 2; ++pass) {
    static aigen_rel_plan plan;
    memset(&plan, 0, sizeof plan);
    scan_table(&plan, 0, left_path, 4, 4);
    scan_col(&plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
    scan_col(&plan, 0, 1, "brand", AIGEN_REL_TYPE_STR, 1);
    scan_col(&plan, 0, 2, "type", AIGEN_REL_TYPE_STR, 2);
    scan_col(&plan, 0, 3, "size", AIGEN_REL_TYPE_I32, 3);
    scan_table(&plan, 1, right_paths[pass], 2, 2);
    scan_col(&plan, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
    scan_col(&plan, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
    aigen_rel_node *proj = &plan.node[2];
    memset(proj, 0, sizeof(*proj));
    proj->kind = AIGEN_REL_NODE_PROJECT;
    proj->u.project.input = 0;
    proj->u.project.count = 4;
    for (uint32_t c = 0; c < 4; ++c)
      proj->u.project.expr[c] = aigen_rel_expr_column(&plan, c);
    aigen_rel_node *join = &plan.node[3];
    memset(join, 0, sizeof(*join));
    join->kind = AIGEN_REL_NODE_JOIN;
    join->u.join.kind = AIGEN_REL_JOIN_INNER;
    join->u.join.left = 2;
    join->u.join.right = 1;
    join->u.join.key_count = 1;
    join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
    join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
    join->u.join.map_count = 4;
    join->out_count = 4;
    join->u.join.out_side[0] = 0;
    join->u.join.out_column[0] = 1;
    join->u.join.out_side[1] = 0;
    join->u.join.out_column[1] = 2;
    join->u.join.out_side[2] = 0;
    join->u.join.out_column[2] = 3;
    join->u.join.out_side[3] = 1;
    join->u.join.out_column[3] = 1;
    join->out_types[0] = AIGEN_REL_TYPE_STR;
    join->out_types[1] = AIGEN_REL_TYPE_STR;
    join->out_types[2] = AIGEN_REL_TYPE_I32;
    join->out_types[3] = AIGEN_REL_TYPE_I32;
    plan.node_count = 4;
    plan.root = 3;
    char error[512] = "";
    expect(aigen_rel_finalize(&plan, error, sizeof error),
           "finalize dense sorted join plan");
    char out_path[128];
    snprintf(out_path, sizeof out_path, "/tmp/aigen_rel_dense_out_%ld_%d",
             (long)getpid(), pass);
    check_plan_against_reference(&plan, out_path, NULL);
    aigen_rel_lane *lane = NULL;
    expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
           "prepare dense sorted join lane");
    aigen_rel_result actual;
    memset(&actual, 0, sizeof actual);
    aigen_rel_profile profile;
    memset(&profile, 0, sizeof profile);
    expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                      sizeof error),
           "run dense sorted join lane");
    expect(actual.table != NULL && actual.table->rows == 6000 &&
               profile.node[3].join_domain == 1,
           "dense sorted join direct domain profile");
    aigen_rel_result_free(&actual);
    char release_error[256] = "";
    expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
           "release dense sorted join lane");
  }
  unlink(left_path);
  for (int pass = 0; pass < 2; ++pass)
    unlink(right_paths[pass]);
}

static void host_group_count_slices_fixture(void) {
  char left_path[128], right_path[128];
  snprintf(left_path, sizeof left_path, "/tmp/aigen_rel_cnt_left_%ld.tsv",
           (long)getpid());
  snprintf(right_path, sizeof right_path, "/tmp/aigen_rel_cnt_right_%ld.tsv",
           (long)getpid());
  FILE *lf = fopen(left_path, "wb");
  FILE *rf = fopen(right_path, "wb");
  expect(lf != NULL && rf != NULL, "open count group fixture files");
  if (!lf || !rf) {
    if (lf) fclose(lf);
    if (rf) fclose(rf);
    return;
  }
  fputs("1\tBrand#12\tTYPE1\t7\n2\tBrand#13\tTYPE2\t9\n3\tBrand#12\tTYPE1\t7\n", lf);
  fputs("1\t10\n1\t11\n1\t12\n1\t13\n2\t20\n2\t21\n3\t30\n", rf);
  expect(fclose(lf) == 0 && fclose(rf) == 0, "close count group fixture");
  static aigen_rel_plan plan;
  memset(&plan, 0, sizeof plan);
  scan_table(&plan, 0, left_path, 4, 4);
  scan_col(&plan, 0, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 0, 1, "brand", AIGEN_REL_TYPE_STR, 1);
  scan_col(&plan, 0, 2, "type", AIGEN_REL_TYPE_STR, 2);
  scan_col(&plan, 0, 3, "size", AIGEN_REL_TYPE_I32, 3);
  scan_table(&plan, 1, right_path, 2, 2);
  scan_col(&plan, 1, 0, "key", AIGEN_REL_TYPE_I32, 0);
  scan_col(&plan, 1, 1, "val", AIGEN_REL_TYPE_I32, 1);
  aigen_rel_node *join = &plan.node[2];
  memset(join, 0, sizeof(*join));
  join->kind = AIGEN_REL_NODE_JOIN;
  join->u.join.kind = AIGEN_REL_JOIN_INNER;
  join->u.join.left = 0;
  join->u.join.right = 1;
  join->u.join.key_count = 1;
  join->u.join.left_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.right_key[0] = aigen_rel_expr_column(&plan, 0);
  join->u.join.map_count = 3;
  join->out_count = 3;
  join->u.join.out_side[0] = 0;
  join->u.join.out_column[0] = 1;
  join->u.join.out_side[1] = 0;
  join->u.join.out_column[1] = 2;
  join->u.join.out_side[2] = 0;
  join->u.join.out_column[2] = 3;
  join->out_types[0] = AIGEN_REL_TYPE_STR;
  join->out_types[1] = AIGEN_REL_TYPE_STR;
  join->out_types[2] = AIGEN_REL_TYPE_I32;
  aigen_rel_node *group = &plan.node[3];
  memset(group, 0, sizeof(*group));
  group->kind = AIGEN_REL_NODE_GROUP;
  group->u.group.input = 2;
  group->u.group.group_count = 3;
  for (uint32_t k = 0; k < 3; ++k)
    group->u.group.group_key[k] = aigen_rel_expr_column(&plan, k);
  group->u.group.aggregate_count = 1;
  group->u.group.aggregate[0].kind = AIGEN_REL_AGG_COUNT;
  group->u.group.aggregate[0].expr = AIGEN_REL_INVALID;
  group->u.group.aggregate[0].result_type = AIGEN_REL_TYPE_I64;
  plan.node_count = 4;
  plan.root = 3;
  char error[512] = "";
  expect(aigen_rel_finalize(&plan, error, sizeof error),
         "finalize count group slices plan");
  check_plan_against_reference(&plan, "/tmp/aigen_rel_cnt_out", NULL);
  aigen_rel_lane *lane = NULL;
  expect(aigen_rel_lane_prepare(&plan, 1, &lane, error, sizeof error),
         "prepare count group slices lane");
  aigen_rel_result actual;
  memset(&actual, 0, sizeof actual);
  aigen_rel_profile profile;
  memset(&profile, 0, sizeof profile);
  expect(aigen_rel_lane_run_profile(lane, &plan, &actual, &profile, error,
                                    sizeof error),
         "run count group slices lane");
  expect(actual.table != NULL && actual.table->rows == 2 &&
             profile.node[3].group_host == 1,
         "count group slices host profile");
  aigen_rel_result_free(&actual);
  char release_error[256] = "";
  expect(aigen_rel_lane_release(lane, release_error, sizeof release_error),
         "release count group slices lane");
  unlink(left_path);
  unlink(right_path);
}

int main(void) {
  q2_fixture();
  q20_fixture();
  q21_fixture();
  m3_features_fixture();
  m3b2_features_fixture();
  operator_fixture();
  selection_fixture();
  sorted_group_fixture();
  dense_group_fixture();
  host_join_build_fixture();
  join_prefilter_fixture();
  host_join_filter_fixture();
  host_group_expr_fixture();
  host_group_keyed_expr_fixture();
  host_join_2key_fixture();
  dense_sorted_inner4_fixture();
  host_group_count_slices_fixture();
  host_group_fixture();
  host_single_group_fixture();
  probe_direct_join_fixture();
  sorted_merge_join_fixture();
  sorted_merge_left4_fixture();
  sorted_merge_mixed5_fixture();
  sorted_merge_left3_fixture();
  group_count_cache_fixture();
  scan_filter_fusion_fixture();
  scan_operator_fusion_fixture();
  scan_fanout_fixture();
  semi_join_stream_fixture();
  semi_sorted_merge_fixture();
  runtime_filter_join_fixture();
  q16_chain_host_only_fixture();
  q19_host_filter_fixture();
  host_filter_dnf_fixture();
  host_filter_string_conj_fixture();
  flow_group_bridge_fixture();
  flow_bridge_edges_fixture();
  host_left_hash_fixture();
  jit_project_need_fixture();
  host_left_wide_selection_fixture();
  {
    const char *codegen_error = NULL;
    expect(aigen_rel_codegen_join_probe(NULL, 0, NULL, &codegen_error) ==
               NULL &&
               codegen_error != NULL,
           "join probe codegen rejects invalid arguments");
  }
  if (failures != 0) {
    fprintf(stderr, "%d rel kernel test(s) failed\n", failures);
    return 1;
  }
  puts("rel kernel tests passed");
  return 0;
}
