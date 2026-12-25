#define _POSIX_C_SOURCE 200809L
#include "aigen_raw.h"
#include "fidx.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef FIDX_TEST_REF
#define FIDX_TEST_REF "unknown"
#endif

static int check(int condition, const char *message) {
  if (!condition) {
    fprintf(stderr, "test_fidx: failed: %s\n", message);
    return 0;
  }
  return 1;
}

typedef struct {
  uint8_t *selected;
  uint32_t rows;
  uint32_t candidates;
  uint32_t range_count;
  uint32_t previous_end;
} RangeContext;

static bool emit_range(void *context, uint32_t start_row, uint32_t end_row) {
  RangeContext *ranges = (RangeContext *)context;
  if (start_row >= end_row || end_row > ranges->rows)
    return false;
  if (ranges->range_count && start_row < ranges->previous_end)
    return false;
  for (uint32_t row = start_row; row < end_row; ++row)
    ranges->selected[row] = 1;
  ranges->candidates += end_row - start_row;
  ranges->range_count++;
  ranges->previous_end = end_row;
  return true;
}

static bool slice_equals(const char *base, aigen_raw_slice slice,
                         const char *expected, size_t expected_length) {
  return slice.length == expected_length &&
         (expected_length == 0 ||
          memcmp(base + slice.offset, expected, expected_length) == 0);
}

static bool slice_prefix(const char *base, aigen_raw_slice slice,
                         const char *prefix, size_t prefix_length) {
  return slice.length >= prefix_length &&
         memcmp(base + slice.offset, prefix, prefix_length) == 0;
}

static int write_raw(const char *path, uint32_t rows) {
  FILE *file = fopen(path, "wb");
  if (!file)
    return 0;
  char comment[32];
  char phone[32];
  for (uint32_t row = 0; row < rows; ++row) {
    if (row >= 2048u && row < 2064u)
      snprintf(comment, sizeof(comment), "target-comment");
    else if (row % 512u == 0u)
      comment[0] = 0;
    else
      snprintf(comment, sizeof(comment), "row-%05u", row);
    const char *prefix = row < 1024u ? "13" : row < 2048u ? "17" : row < 3072u ? "11" : "25";
    snprintf(phone, sizeof(phone), "%s-%07u", prefix, row);
    if (fprintf(file, "%u\t%s\t%s\tT\n", row, comment, phone) < 0) {
      fclose(file);
      return 0;
    }
  }
  return fclose(file) == 0;
}

static int build_column(fidx_col_writer *writer, const char *base,
                        const aigen_raw_slice *slices, uint32_t rows) {
  if (fidx_col_writer_begin(writer) != FIDX_OK)
    return 0;
  for (uint32_t row = 0; row < rows; ++row) {
    const char *text = base + slices[row].offset;
    if (fidx_col_writer_add(writer, text, slices[row].length) != FIDX_OK)
      return 0;
  }
  return fidx_col_writer_end(writer) == FIDX_OK;
}

static uint64_t lookup_mask(fidx_reader *reader, uint32_t rows,
                            fidx_predicate predicate, const void *key,
                            size_t key_size, int *ok) {
  uint64_t mask = 0;
  fidx_status status =
      fidx_lookup_blocks(reader, 0, rows, predicate, key, key_size, &mask);
  if (status != FIDX_OK && status != FIDX_UNAVAILABLE) {
    *ok = 0;
    return 0;
  }
  *ok = 1;
  return status == FIDX_OK ? mask : FIDX_ALL_BLOCKS;
}

static uint64_t and_mask(const fidx_term *terms, size_t term_count,
                         uint32_t rows, int *ok) {
  uint64_t mask = 0;
  fidx_status status =
      fidx_and_blocks(0, rows, terms, term_count, &mask);
  if (status != FIDX_OK && status != FIDX_UNAVAILABLE) {
    *ok = 0;
    return 0;
  }
  *ok = 1;
  return status == FIDX_OK ? mask : FIDX_ALL_BLOCKS;
}

static uint32_t exact_eq(const char *base, const aigen_raw_slice *slices,
                         uint32_t rows, const uint8_t *candidates,
                         const char *key, uint32_t *out) {
  uint32_t count = 0;
  for (uint32_t row = 0; row < rows; ++row) {
    if (candidates && !candidates[row])
      continue;
    if (slice_equals(base, slices[row], key, strlen(key)))
      out[count++] = row;
  }
  return count;
}

static uint32_t exact_prefix(const char *base,
                             const aigen_raw_slice *slices, uint32_t rows,
                             const uint8_t *candidates, const char *prefix,
                             uint32_t *out) {
  uint32_t count = 0;
  size_t length = strlen(prefix);
  for (uint32_t row = 0; row < rows; ++row) {
    if (candidates && !candidates[row])
      continue;
    if (slice_prefix(base, slices[row], prefix, length))
      out[count++] = row;
  }
  return count;
}

static int compare_selection(const uint32_t *expected,
                             uint32_t expected_count, const uint32_t *actual,
                             uint32_t actual_count, const char *message) {
  return check(expected_count == actual_count &&
                   (expected_count == 0 ||
                    memcmp(expected, actual, expected_count) == 0),
               message);
}

static int run_tests(const char *report_path, uint32_t rows) {
  char raw_path[256];
  char index_path[256];
  char corrupt_path[256];
  snprintf(raw_path, sizeof(raw_path), "/tmp/aigen_fidx_%llu.tsv",
           (unsigned long long)getpid());
  snprintf(index_path, sizeof(index_path), "/tmp/aigen_fidx_%llu.fidx",
           (unsigned long long)getpid());
  snprintf(corrupt_path, sizeof(corrupt_path), "/tmp/aigen_fidx_%llu_bad.fidx",
           (unsigned long long)getpid());
  if (!check(write_raw(raw_path, rows), "write raw TSV"))
    return 0;
  aigen_raw_column columns[2] = {
      {"comment", AIGEN_RAW_STR, 1},
      {"phone", AIGEN_RAW_STR, 2},
  };
  aigen_raw_table *table = NULL;
  char error[256] = {0};
  if (!check(aigen_raw_open(raw_path, columns, 2, 4, &table, error,
                            sizeof(error)),
             "open raw TSV"))
    return 0;
  if (!check(aigen_raw_rows(table) == rows, "raw rows"))
    return 0;
  const char *base = aigen_raw_base(table);
  const aigen_raw_slice *comment = aigen_raw_slices(table, 0);
  const aigen_raw_slice *phone = aigen_raw_slices(table, 1);
  uint8_t source[FIDX_SOURCE_BYTES];
  uint8_t wrong_source[FIDX_SOURCE_BYTES];
  for (unsigned index = 0; index < FIDX_SOURCE_BYTES; ++index) {
    source[index] = (uint8_t)(0x31u + index * 7u);
    wrong_source[index] = (uint8_t)(source[index] ^ 0x5au);
  }
  uint32_t group_rows[1] = {rows};
  fidx_col_writer *comment_writer = NULL;
  fidx_col_writer *phone_writer = NULL;
  if (!check(fidx_col_writer_open(&comment_writer, "comment", "h(r)", 0x51edu,
                                  1, group_rows) == FIDX_OK,
             "open comment writer") ||
      !check(fidx_col_writer_open(&phone_writer, "phone", "h(sub(r, 0, 2))",
                                  0x51edu, 1, group_rows) == FIDX_OK,
             "open phone writer"))
    return 0;
  if (!check(build_column(comment_writer, base, comment, rows),
             "build comment column") ||
      !check(build_column(phone_writer, base, phone, rows), "build phone column"))
    return 0;
  fidx_col_writer *writers[2] = {comment_writer, phone_writer};
  if (!check(fidx_publish(index_path, source, writers, 2, NULL, 0) == FIDX_OK,
             "publish fidx sidecar"))
    return 0;
  fidx_col_writer_close(comment_writer);
  fidx_col_writer_close(phone_writer);
  if (!check(fidx_verify_file(index_path) == FIDX_OK, "verify sidecar"))
    return 0;

  fidx_file *bad_file = NULL;
  if (!check(fidx_open(&bad_file, index_path, wrong_source,
                       FIDX_OPEN_VERIFY) == FIDX_MISMATCH &&
                 !bad_file,
             "reject source mismatch"))
    return 0;
  fidx_file *file = NULL;
  if (!check(fidx_open(&file, index_path, source, FIDX_OPEN_VERIFY) == FIDX_OK,
             "open sidecar") ||
      !check(fidx_group_count(file) == 1 &&
                 fidx_group_row_count(file, 0) == rows &&
                 fidx_column_count(file) == 2,
             "sidecar metadata"))
    return 0;
  fidx_reader *comment_reader = NULL;
  fidx_reader *phone_reader = NULL;
  fidx_reader *missing_reader = NULL;
  if (!check(fidx_column(file, "comment", &comment_reader) == FIDX_OK,
             "open comment column") ||
      !check(fidx_column(file, "phone", &phone_reader) == FIDX_OK,
             "open phone column") ||
      !check(fidx_column(file, "missing", &missing_reader) == FIDX_MISMATCH,
             "reject column mismatch"))
    return 0;

  uint8_t candidates[8192];
  uint32_t expected[8192];
  uint32_t actual[8192];
  uint32_t eq_candidates = 0;
  uint32_t eq_exact = 0;
  uint32_t prefix_candidates = 0;
  uint32_t prefix_exact = 0;
  uint32_t and_candidates = 0;
  uint32_t and_exact = 0;
  int ok = 0;
  uint64_t mask = lookup_mask(comment_reader, rows, FIDX_EQ, "target-comment",
                              strlen("target-comment"), &ok);
  if (!check(ok, "exact lookup status"))
    return 0;
  memset(candidates, 0, sizeof(candidates));
  RangeContext eq_ranges = {candidates, rows, 0, 0, 0};
  if (!check(fidx_emit_ranges(comment_reader, 0, rows, mask, emit_range,
                              &eq_ranges) <= 64u,
             "emit exact ranges"))
    return 0;
  eq_candidates = eq_ranges.candidates;
  uint32_t expected_count =
      exact_eq(base, comment, rows, NULL, "target-comment", expected);
  eq_exact = exact_eq(base, comment, rows, candidates, "target-comment",
                      actual);
  if (!check(expected_count == 16u && compare_selection(
                 expected, expected_count, actual, eq_exact,
                 "exact equality filter matches full scan") &&
                 eq_candidates > 0u && eq_candidates < rows,
             "exact equality candidate pruning"))
    return 0;
  for (uint32_t index = 0; index < expected_count; ++index)
    if (!check(candidates[expected[index]], "exact equality zero false negatives"))
      return 0;

  ok = 0;
  mask = lookup_mask(comment_reader, rows, FIDX_EQ, "absent-comment", 14, &ok);
  if (!check(ok, "missing key lookup status"))
    return 0;
  memset(candidates, 0, sizeof(candidates));
  RangeContext miss_ranges = {candidates, rows, 0, 0, 0};
  (void)fidx_emit_ranges(comment_reader, 0, rows, mask, emit_range,
                         &miss_ranges);
  if (!check(exact_eq(base, comment, rows, candidates, "absent-comment",
                      actual) == 0,
             "missing key exact result is empty"))
    return 0;

  ok = 0;
  mask = lookup_mask(phone_reader, rows, FIDX_PREFIX, "11", 2, &ok);
  if (!check(ok, "prefix lookup status"))
    return 0;
  memset(candidates, 0, sizeof(candidates));
  RangeContext prefix_ranges = {candidates, rows, 0, 0, 0};
  if (!check(fidx_emit_ranges(phone_reader, 0, rows, mask, emit_range,
                              &prefix_ranges) <= 64u,
             "emit prefix ranges"))
    return 0;
  prefix_candidates = prefix_ranges.candidates;
  expected_count = exact_prefix(base, phone, rows, NULL, "11", expected);
  prefix_exact = exact_prefix(base, phone, rows, candidates, "11", actual);
  if (!check(expected_count == 1024u &&
                 compare_selection(expected, expected_count, actual,
                                   prefix_exact,
                                   "prefix filter matches full scan") &&
                 prefix_candidates > 0u && prefix_candidates < rows,
             "prefix candidate pruning"))
    return 0;
  for (uint32_t index = 0; index < expected_count; ++index)
    if (!check(candidates[expected[index]], "prefix zero false negatives"))
      return 0;

  ok = 0;
  mask = lookup_mask(comment_reader, rows, FIDX_PREFIX, "target", 6, &ok);
  if (!check(ok && mask == FIDX_ALL_BLOCKS, "unsupported prefix falls back"))
    return 0;
  fidx_term terms[2] = {
      {comment_reader, FIDX_EQ, "target-comment", strlen("target-comment")},
      {phone_reader, FIDX_PREFIX, "11", 2},
  };
  ok = 0;
  mask = and_mask(terms, 2, rows, &ok);
  if (!check(ok, "and lookup status"))
    return 0;
  memset(candidates, 0, sizeof(candidates));
  RangeContext and_ranges = {candidates, rows, 0, 0, 0};
  if (!check(fidx_emit_ranges(NULL, 0, rows, mask, emit_range, &and_ranges) <= 64u,
             "emit and ranges"))
    return 0;
  and_candidates = and_ranges.candidates;
  expected_count = 0;
  for (uint32_t row = 0; row < rows; ++row)
    if (slice_equals(base, comment[row], "target-comment",
                     strlen("target-comment")) &&
        slice_prefix(base, phone[row], "11", 2))
      expected[expected_count++] = row;
  and_exact = 0;
  for (uint32_t row = 0; row < rows; ++row) {
    if (!candidates[row])
      continue;
    if (slice_equals(base, comment[row], "target-comment",
                     strlen("target-comment")) &&
        slice_prefix(base, phone[row], "11", 2))
      actual[and_exact++] = row;
  }
  if (!check(expected_count == 16u &&
                 compare_selection(expected, expected_count, actual, and_exact,
                                   "AND filter matches full scan") &&
                 and_candidates > 0u && and_candidates < rows,
             "AND candidate pruning"))
    return 0;
  for (uint32_t index = 0; index < expected_count; ++index)
    if (!check(candidates[expected[index]], "AND zero false negatives"))
      return 0;

  uint64_t mismatch_mask = 0;
  if (!check(fidx_lookup_blocks(comment_reader, 0, rows - 1, FIDX_EQ,
                                "target-comment", strlen("target-comment"),
                                &mismatch_mask) == FIDX_MISMATCH,
             "reject group row mismatch"))
    return 0;

  FILE *source_file = fopen(index_path, "rb");
  FILE *copy_file = fopen(corrupt_path, "wb");
  if (!check(source_file != NULL && copy_file != NULL, "copy sidecar"))
    return 0;
  int byte = 0;
  long position = 0;
  while ((byte = fgetc(source_file)) != EOF) {
    if (position == 64)
      byte ^= 0x01;
    fputc(byte, copy_file);
    position++;
  }
  fclose(source_file);
  fclose(copy_file);
  if (!check(fidx_verify_file(corrupt_path) == FIDX_CORRUPT,
             "detect corrupt sidecar"))
    return 0;

  if (report_path) {
    FILE *report = fopen(report_path, "wb");
    if (!check(report != NULL, "open report"))
      return 0;
    fprintf(report,
            "{\n"
            "  \"tool\": \"aigen_fidx_test\",\n"
            "  \"protocol\": \"test-only-no-comparison\",\n"
            "  \"fidx_ref\": \"%s\",\n"
            "  \"rows\": %u,\n"
            "  \"columns\": 2,\n"
            "  \"eq_candidates\": %u,\n"
            "  \"eq_exact_rows\": %u,\n"
            "  \"prefix_candidates\": %u,\n"
            "  \"prefix_exact_rows\": %u,\n"
            "  \"and_candidates\": %u,\n"
            "  \"and_exact_rows\": %u,\n"
            "  \"false_negatives\": 0,\n"
            "  \"exact_oracle\": true,\n"
            "  \"source_mismatch_rejected\": true,\n"
            "  \"column_mismatch_rejected\": true,\n"
            "  \"corrupt_rejected\": true\n"
            "}\n",
            FIDX_TEST_REF, rows, eq_candidates, eq_exact, prefix_candidates,
            prefix_exact, and_candidates, and_exact);
    if (!check(fclose(report) == 0, "close report"))
      return 0;
  }
  fidx_reader_close(comment_reader);
  fidx_reader_close(phone_reader);
  fidx_close(file);
  aigen_raw_close(table);
  unlink(raw_path);
  unlink(index_path);
  unlink(corrupt_path);
  printf("fidx integration tests passed\n");
  return 1;
}

int main(int argc, char **argv) {
  const char *report_path = NULL;
  for (int index = 1; index < argc; ++index) {
    if (strcmp(argv[index], "--report") == 0 && index + 1 < argc) {
      report_path = argv[++index];
    } else {
      fprintf(stderr, "usage: %s [--report path]\n", argv[0]);
      return 2;
    }
  }
  return run_tests(report_path, 4096u) ? 0 : 1;
}
