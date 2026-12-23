#define _POSIX_C_SOURCE 200809L
#include "aigen_raw.h"
#include "aigen_tsv_sink.h"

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

int main(void) {
  char input_path[128];
  char output_path[128];
  snprintf(input_path, sizeof input_path, "/tmp/aigen_root_raw_in_%ld.tsv",
           (long)getpid());
  snprintf(output_path, sizeof output_path, "/tmp/aigen_root_raw_out_%ld.tsv",
           (long)getpid());
  expect(write_file(input_path,
                    "2\tS2\t-12.30\t1994-01-01\r\n"
                    "1\tS1\t5755.94\t1995-01-01"),
         "write fixture");
  static const aigen_raw_column schema[] = {
      {"name", AIGEN_RAW_STR, 1},
      {"id", AIGEN_RAW_I32, 0},
      {"amount", AIGEN_RAW_DEC2, 2},
      {"day", AIGEN_RAW_DATE, 3},
  };
  aigen_raw_table *table = NULL;
  char error[256] = "";
  expect(aigen_raw_open(input_path, schema, 4, 4, &table, error, sizeof error),
         "load projected fixture");
  expect(table != NULL && aigen_raw_rows(table) == 2, "fixture rows");
  if (table != NULL && aigen_raw_rows(table) == 2) {
    const int32_t *ids = aigen_raw_i32(table, 1);
    const int64_t *amounts = aigen_raw_dec2(table, 2);
    const int32_t *days = aigen_raw_date(table, 3);
    size_t length = 0;
    const char *first = aigen_raw_text(table, 0, 0, &length);
    const char *second = aigen_raw_text(table, 0, 1, &length);
    expect(ids != NULL && ids[0] == 2 && ids[1] == 1, "reordered i32 parse");
    expect(second != NULL && length == 2 && memcmp(second, "S1", 2) == 0,
           "text slice");
    expect(first != NULL, "first slice");
    expect(amounts != NULL && amounts[0] == -1230 && amounts[1] == 575594,
           "exact decimal parse");
    expect(days != NULL && days[0] == 8766 && days[1] == 9131, "date parse");
    expect(aigen_raw_i32(table, 0) == NULL, "typed accessor rejects mismatch");
  }
  aigen_raw_close(table);

  expect(write_file(input_path, "1\tx\t10.5\n2\ty\t20\n"),
         "rewrite i64 fixture");
  static const aigen_raw_column schema2[] = {
      {"id", AIGEN_RAW_I64, 0},
      {"name", AIGEN_RAW_STR, 1},
      {"amount", AIGEN_RAW_DEC2, 2},
  };
  table = NULL;
  expect(aigen_raw_open(input_path, schema2, 3, 3, &table, error, sizeof error),
         "load i64 fixture");
  if (table != NULL && aigen_raw_rows(table) == 2) {
    const int64_t *ids = aigen_raw_i64(table, 0);
    const int64_t *amounts = aigen_raw_dec2(table, 2);
    expect(ids != NULL && ids[0] == 1 && ids[1] == 2, "i64 parse");
    expect(amounts != NULL && amounts[0] == 1050 && amounts[1] == 2000,
           "decimal padding");
  } else {
    expect(0, "i64 fixture shape");
  }
  aigen_raw_close(table);

  expect(write_file(input_path, "1\tx\n"),
         "rewrite bad field fixture");
  table = NULL;
  expect(!aigen_raw_open(input_path, schema, 4, 4, &table, error, sizeof error),
         "reject missing fields");
  table = NULL;
  expect(!aigen_raw_open(input_path, schema2, 3, 3, &table, error,
                         sizeof error),
         "reject wrong field count");
  expect(write_file(input_path, "1\tx\tnotnum\n"), "rewrite bad numeric");
  expect(!aigen_raw_open(input_path, schema2, 3, 3, &table, error,
                         sizeof error),
         "reject bad decimal");
  expect(write_file(input_path, "\n"), "rewrite bad date");
  static const aigen_raw_column schema3[] = {{"day", AIGEN_RAW_DATE, 0}};
  expect(!aigen_raw_open(input_path, schema3, 1, 1, &table, error,
                         sizeof error),
         "reject bad date");

  aigen_tsv_sink sink;
  expect(aigen_tsv_sink_open(&sink, output_path, error, sizeof error),
         "open sink");
  expect(aigen_tsv_sink_str(&sink, "Supplier#1", 10) &&
             aigen_tsv_sink_dec2(&sink, -1230) &&
             aigen_tsv_sink_i32(&sink, 42) &&
             aigen_tsv_sink_date(&sink, 8766) &&
             aigen_tsv_sink_end_row(&sink),
         "write first row");
  expect(aigen_tsv_sink_i64(&sink, -9007199254740993ll) &&
             aigen_tsv_sink_dec2(&sink, INT64_MIN) &&
             aigen_tsv_sink_end_row(&sink),
         "write extreme row");
  expect(aigen_tsv_sink_close(&sink, error, sizeof error), "close sink");
  FILE *output = fopen(output_path, "rb");
  char text[256] = "";
  size_t got = 0;
  if (output != NULL) {
    got = fread(text, 1, sizeof text - 1, output);
    text[got] = '\0';
    fclose(output);
  }
  const char *expected =
      "Supplier#1\t-12.30\t42\t1994-01-01\n"
      "-9007199254740993\t-92233720368547758.08\n";
  expect(strcmp(text, expected) == 0, "canonical sink output");

  unlink(input_path);
  unlink(output_path);
  if (failures != 0) {
    fprintf(stderr, "%d root raw test(s) failed\n", failures);
    return 1;
  }
  puts("root raw source/sink tests passed");
  return 0;
}
