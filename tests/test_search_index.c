#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#include "aigen_rel_exec.h"
#include "aigen_search_index.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int check(int condition, const char *message) {
  if (!condition) {
    fprintf(stderr, "test_search_index: failed: %s\n", message);
    return 0;
  }
  return 1;
}

static int write_rows(const char *path, uint64_t rows) {
  FILE *file = fopen(path, "wb");
  if (!file)
    return 0;
  for (uint64_t row = 0; row < rows; ++row) {
    const char *comment = "ordinary line";
    if (row % 97u == 3u)
      comment = "yield special requests quickly";
    else if (row % 53u == 7u)
      comment = "special ticket only";
    else if (row % 211u == 11u)
      comment = "the requests arrive early";
    else if (row % 17u == 0u)
      comment = "a";
    fprintf(file, "%llu\t%s\t%llu\n", (unsigned long long)row, comment,
            (unsigned long long)(row * 3u));
  }
  return fclose(file) == 0;
}

static int build_slices(const char *buffer, size_t size, uint32_t field_index,
                        uint32_t field_count, aigen_raw_slice *slices,
                        uint64_t *rows_out) {
  uint64_t rows = 0;
  size_t start = 0;
  while (start < size) {
    size_t end = start;
    while (end < size && buffer[end] != '\n')
      end++;
    size_t line_end = end;
    if (line_end > start && buffer[line_end - 1] == '\r')
      line_end--;
    uint32_t field = 0;
    size_t field_start = start;
    uint32_t selected_offset = 0, selected_length = 0;
    for (size_t index = start; index <= line_end; ++index) {
      int separator = index == line_end || buffer[index] == '\t';
      if (!separator)
        continue;
      if (field == field_index) {
        selected_offset = (uint32_t)(field_start);
        selected_length = (uint32_t)(index - field_start);
      }
      field++;
      field_start = index + 1u;
    }
    if (field != field_count || field <= field_index)
      return 0;
    slices[rows].offset = selected_offset;
    slices[rows].length = selected_length;
    rows++;
    start = end + 1u;
  }
  *rows_out = rows;
  return 1;
}

static uint64_t reference_filter(const char *base,
                                 const aigen_raw_slice *slices, uint64_t rows,
                                 const uint64_t *input_sel, uint64_t input_rows,
                                 const char *pattern,
                                 const aigen_rel_like_program *program,
                                 int negate, uint64_t *out) {
  (void)rows;
  uint64_t count = 0;
  for (uint64_t index = 0; index < input_rows; ++index) {
    uint64_t row = input_sel ? input_sel[index] : index;
    const aigen_raw_slice *slice = &slices[row];
    int matched = (int)aigen_rel_like_bytes(base + slice->offset,
                                            slice->length, pattern,
                                            (uint32_t)strlen(pattern));
    (void)program;
    if (negate)
      matched = !matched;
    if (matched)
      out[count++] = row;
  }
  return count;
}

int main(void) {
  char raw_path[256];
  char index_path[256];
  snprintf(raw_path, sizeof(raw_path), "/tmp/aigen_search_raw_%llu.tsv",
           (unsigned long long)getpid());
  snprintf(index_path, sizeof(index_path), "/tmp/aigen_search_idx_%llu.sidx",
           (unsigned long long)getpid());
  const uint64_t rows = 4096;
  if (!check(write_rows(raw_path, rows), "write raw rows"))
    return 1;
  uint64_t built_rows = 0, raw_size = 0;
  char error[256] = {0};
  if (!check(aigen_search_index_build(raw_path, 1, 3, index_path, &built_rows,
                                      &raw_size, error, sizeof(error)),
             "build index")) {
    fprintf(stderr, "build error: %s\n", error);
    return 1;
  }
  if (!check(built_rows == rows && raw_size > 0, "build stats"))
    return 1;
  aigen_search_index *index = NULL;
  if (!check(aigen_search_index_open(index_path, rows, raw_size, 1, 3, &index,
                                     error, sizeof(error)),
             "open index"))
    return 1;
  if (!check(aigen_search_index_rows(index) == rows, "open rows"))
    return 1;
  aigen_search_index *rejected = NULL;
  if (!check(!aigen_search_index_open(index_path, rows + 1, raw_size, 1, 3,
                                      &rejected, error, sizeof(error)),
             "reject stale rows"))
    return 1;
  if (!check(!aigen_search_index_open(index_path, rows, raw_size + 1, 1, 3,
                                      &rejected, error, sizeof(error)),
             "reject stale raw size"))
    return 1;
  if (!check(!aigen_search_index_open(index_path, rows, raw_size, 2, 3,
                                      &rejected, error, sizeof(error)),
             "reject field mismatch"))
    return 1;

  FILE *file = fopen(raw_path, "rb");
  if (!check(file != NULL, "reopen raw"))
    return 1;
  char *buffer = malloc((size_t)raw_size + 1u);
  if (!check(buffer != NULL, "raw allocation"))
    return 1;
  if (!check(fread(buffer, 1, (size_t)raw_size, file) == (size_t)raw_size,
             "raw read"))
    return 1;
  fclose(file);
  aigen_raw_slice *slices = calloc((size_t)rows, sizeof(*slices));
  uint64_t parsed_rows = 0;
  if (!check(slices != NULL &&
                 build_slices(buffer, (size_t)raw_size, 1, 3, slices,
                              &parsed_rows) &&
                 parsed_rows == rows,
             "parse slices"))
    return 1;

  aigen_search_signature special_mask, requests_mask, short_mask;
  aigen_search_index_segment_mask("special", 7, &special_mask);
  aigen_search_index_segment_mask("requests", 8, &requests_mask);
  aigen_search_index_segment_mask("spec", 4, &short_mask);
  if (!check((special_mask.lo || special_mask.hi) &&
                 (requests_mask.lo || requests_mask.hi) &&
                 !short_mask.lo && !short_mask.hi,
             "segment masks"))
    return 1;
  const aigen_search_signature *signatures =
      aigen_search_index_signatures(index);
  for (uint64_t row = 0; row < rows; ++row) {
    const aigen_raw_slice *slice = &slices[row];
    if (slice->length >= 7 &&
        memmem(buffer + slice->offset, slice->length, "special", 7)) {
      aigen_search_signature signature = signatures[row];
      if (!check((signature.lo & special_mask.lo) == special_mask.lo &&
                     (signature.hi & special_mask.hi) == special_mask.hi,
                 "signature superset for special"))
        return 1;
    }
  }

  const char *patterns[] = {"%special%requests%", "%special%missing%",
                            "special%", "%requests", "%spec%req%",
                            "%special_requests%"};
  int negations[] = {0, 1};
  uint64_t *expected = calloc((size_t)rows, sizeof(*expected));
  uint64_t *actual = calloc((size_t)rows, sizeof(*actual));
  uint64_t *indexed = calloc((size_t)rows, sizeof(*indexed));
  uint64_t *selected = calloc((size_t)rows, sizeof(*selected));
  if (!check(expected && actual && indexed && selected, "output allocation"))
    return 1;
  for (size_t p = 0; p < sizeof(patterns) / sizeof(patterns[0]); ++p) {
    const char *pattern = patterns[p];
    uint32_t pattern_length = (uint32_t)strlen(pattern);
    aigen_rel_like_program program;
    aigen_rel_like_compile_pattern(pattern, pattern_length, &program);
    for (size_t n = 0; n < 2u; ++n) {
      int negate = negations[n];
      uint64_t expected_count =
          reference_filter(buffer, slices, rows, NULL, rows, pattern, &program,
                           negate, expected);
      uint64_t actual_count = aigen_rel_filter_like_rows(
          buffer, slices, rows, NULL, pattern, pattern_length, &program,
          negate, actual);
      if (!check(actual_count == expected_count &&
                     memcmp(expected, actual,
                            (size_t)expected_count * sizeof(uint64_t)) == 0,
                 "host filter matches reference"))
        return 1;
      aigen_search_signature masks[2];
      uint32_t mask_count = 0;
      for (uint32_t slot = 0; slot < program.segment_count; ++slot) {
        if (program.length[slot] < AIGEN_SEARCH_INDEX_MIN_SEGMENT)
          continue;
        aigen_search_index_segment_mask(pattern + program.offset[slot],
                                        program.length[slot],
                                        &masks[mask_count]);
        if (masks[mask_count].lo || masks[mask_count].hi)
          mask_count++;
      }
      uint64_t indexed_count = aigen_rel_filter_like_indexed_rows(
          buffer, slices, rows, pattern, pattern_length, &program, signatures,
          masks, mask_count, negate, indexed);
      if (!check(indexed_count == expected_count &&
                     memcmp(expected, indexed,
                            (size_t)expected_count * sizeof(uint64_t)) == 0,
                 "indexed filter matches reference"))
        return 1;
    }
  }
  uint64_t selected_count = 0;
  for (uint64_t row = 0; row < rows; row += 2u)
    selected[selected_count++] = row;
  aigen_rel_like_program program;
  aigen_rel_like_compile_pattern("%special%requests%", 18, &program);
  uint64_t expected_count = reference_filter(
      buffer, slices, rows, selected, selected_count, "%special%requests%",
      &program, 0, expected);
  uint64_t actual_count =
      aigen_rel_filter_like_rows(buffer, slices, selected_count, selected,
                                 "%special%requests%", 18, &program, 0, actual);
  if (!check(actual_count == expected_count &&
                 memcmp(expected, actual,
                        (size_t)expected_count * sizeof(uint64_t)) == 0,
             "selected input mapping"))
    return 1;

  aigen_search_index_close(index);
  free(selected);
  free(indexed);
  free(actual);
  free(expected);
  free(slices);
  free(buffer);
  unlink(index_path);
  unlink(raw_path);
  printf("search index tests passed\n");
  return 0;
}
