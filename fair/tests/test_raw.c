#include "aigen_raw_source.h"
#include "aigen_tsv_sink.h"

#include <inttypes.h>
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

int main(void) {
  char input_path[128];
  char output_path[128];
  snprintf(input_path, sizeof input_path, "/tmp/aigen_raw_in_%ld.tsv",
           (long)getpid());
  snprintf(output_path, sizeof output_path, "/tmp/aigen_raw_out_%ld.tsv",
           (long)getpid());
  FILE *input = fopen(input_path, "wb");
  expect(input != NULL, "create fixture");
  if (input != NULL) {
    fputs("2\tS2\t-12.30\t1994-01-01\n1\tS1\t5755.94\t1995-01-01\n", input);
    fclose(input);
  }
  static const aigen_raw_column schema[] = {
      {"id", AIGEN_RAW_I32},
      {"name", AIGEN_RAW_STR},
      {"amount", AIGEN_RAW_DEC2},
      {"day", AIGEN_RAW_DATE},
  };
  aigen_raw_table *table = NULL;
  char error[256] = "";
  expect(aigen_raw_open(input_path, schema, 4, &table, error, sizeof error),
         "load raw fixture");
  expect(table != NULL && aigen_raw_rows(table) == 2, "fixture shape");
  if (table != NULL && aigen_raw_rows(table) == 2) {
    const int32_t *ids = aigen_raw_i32(table, 0);
    const char *const *names = aigen_raw_str(table, 1);
    const int64_t *amounts = aigen_raw_dec2(table, 2);
    const int32_t *days = aigen_raw_date(table, 3);
    expect(ids != NULL && ids[0] == 2, "i32 parse");
    expect(names != NULL && strcmp(names[1], "S1") == 0, "text parse");
    expect(amounts != NULL && amounts[0] == -1230 &&
               amounts[1] == 575594,
           "decimal parse");
    expect(days != NULL && days[0] == 8766 && days[1] == 9131, "date parse");
  }

  aigen_tsv_sink sink;
  expect(aigen_tsv_sink_open(&sink, output_path, error, sizeof error),
         "open sink");
  expect(aigen_tsv_sink_str(&sink, "Supplier#1") &&
             aigen_tsv_sink_dec2(&sink, -1230) &&
             aigen_tsv_sink_i64(&sink, 42) &&
             aigen_tsv_sink_end_row(&sink),
         "write row");
  expect(aigen_tsv_sink_close(&sink, error, sizeof error), "close sink");
  FILE *output = fopen(output_path, "rb");
  char line[128] = "";
  if (output != NULL) {
    if (fgets(line, sizeof line, output) == NULL)
      line[0] = '\0';
    fclose(output);
  }
  expect(strcmp(line, "Supplier#1\t-12.30\t42\n") == 0,
         "canonical sink output");
  aigen_raw_close(table);
  unlink(input_path);
  unlink(output_path);

  char empty_path[128];
  char growth_path[128];
  char bad_path[128];
  snprintf(empty_path, sizeof empty_path, "/tmp/aigen_raw_empty_%ld.tsv",
           (long)getpid());
  snprintf(growth_path, sizeof growth_path, "/tmp/aigen_raw_growth_%ld.tsv",
           (long)getpid());
  snprintf(bad_path, sizeof bad_path, "/tmp/aigen_raw_bad_%ld.tsv",
           (long)getpid());

  FILE *empty = fopen(empty_path, "wb");
  expect(empty != NULL, "create empty fixture");
  if (empty != NULL)
    fclose(empty);
  table = NULL;
  error[0] = '\0';
  expect(aigen_raw_open(empty_path, schema, 4, &table, error, sizeof error),
         "load empty fixture");
  expect(table != NULL && aigen_raw_rows(table) == 0 &&
             aigen_raw_bytes(table) == 0,
         "empty fixture shape");
  aigen_raw_close(table);
  unlink(empty_path);

  static const aigen_raw_column two_schema[] = {
      {"id", AIGEN_RAW_I32},
      {"name", AIGEN_RAW_STR},
  };
  FILE *growth = fopen(growth_path, "wb");
  expect(growth != NULL, "create growth fixture");
  if (growth != NULL) {
    fputs("1\t", growth);
    for (int i = 0; i < 100; ++i)
      fputc('a', growth);
    fputc('\n', growth);
    for (int i = 0; i < 4999; ++i)
      fputs("1\tx\n", growth);
    fputs("1\ty", growth);
    fclose(growth);
  }
  table = NULL;
  error[0] = '\0';
  expect(aigen_raw_open(growth_path, two_schema, 2, &table, error,
                        sizeof error),
         "load growth fixture");
  expect(table != NULL && aigen_raw_rows(table) == 5001,
         "growth fixture rows");
  if (table != NULL && aigen_raw_rows(table) == 5001) {
    const char *const *names = aigen_raw_str(table, 1);
    expect(names != NULL && strlen(names[0]) == 100 && names[0][0] == 'a',
           "long first string");
    expect(names != NULL && strcmp(names[5000], "y") == 0,
           "unterminated final string");
  }
  aigen_raw_close(table);
  unlink(growth_path);

  FILE *bad = fopen(bad_path, "wb");
  expect(bad != NULL, "create bad fixture");
  if (bad != NULL) {
    fputs("1\tx\ty\n", bad);
    fclose(bad);
  }
  table = NULL;
  error[0] = '\0';
  expect(!aigen_raw_open(bad_path, two_schema, 2, &table, error, sizeof error),
         "reject extra field");
  expect(table == NULL && strstr(error, "wrong field count") != NULL,
         "shape error message");
  unlink(bad_path);

  if (failures != 0) {
    fprintf(stderr, "%d raw source/sink test(s) failed\n", failures);
    return 1;
  }
  puts("raw source/sink tests passed");
  return 0;
}
