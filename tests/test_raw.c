#define _POSIX_C_SOURCE 200809L
#include "aigen_raw.h"
#include "aigen_tsv_sink.h"

#include <stdint.h>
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

static void fill_date_filter4(aigen_raw_filter *filter) {
  memset(filter, 0, sizeof(*filter));
  filter->leaf_count = 5;
  filter->leaf[0].column = 0;
  filter->leaf[0].type = AIGEN_RAW_DATE;
  filter->leaf[0].op = AIGEN_RAW_FILTER_GE;
  filter->leaf[0].constant = 8766;
  filter->leaf[1].column = 0;
  filter->leaf[1].type = AIGEN_RAW_DATE;
  filter->leaf[1].op = AIGEN_RAW_FILTER_LT;
  filter->leaf[1].constant = 9131;
  filter->leaf[2].column = 1;
  filter->leaf[2].type = AIGEN_RAW_DEC2;
  filter->leaf[2].op = AIGEN_RAW_FILTER_LT;
  filter->leaf[2].constant = 2400;
  filter->leaf[3].column = 3;
  filter->leaf[3].type = AIGEN_RAW_DEC2;
  filter->leaf[3].op = AIGEN_RAW_FILTER_GE;
  filter->leaf[3].constant = 500;
  filter->leaf[4].column = 3;
  filter->leaf[4].type = AIGEN_RAW_DEC2;
  filter->leaf[4].op = AIGEN_RAW_FILTER_LE;
  filter->leaf[4].constant = 700;
}

static int write_file(const char *path, const char *content) {
  FILE *file = fopen(path, "wb");
  if (!file)
    return 0;
  size_t length = strlen(content);
  int ok = fwrite(content, 1, length, file) == length;
  return fclose(file) == 0 && ok;
}

static int slice_matches(const aigen_raw_tile *tile, uint32_t column,
                         uint64_t row, const char *text) {
  const aigen_raw_slice *slices = (const aigen_raw_slice *)tile->data[column];
  size_t length = strlen(text);
  return slices != NULL && slices[row].length == length &&
         memcmp(tile->base + slices[row].offset, text, length) == 0;
}

int main(void) {
  aigen_raw_slice wide = aigen_raw_slice_make(UINT64_C(0x123456789a), 0xABCDEFu);
  expect(sizeof(aigen_raw_slice) == 8 && wide.offset == UINT64_C(0x123456789a) &&
             wide.length == 0xABCDEFu,
         "wide raw slice packs 40-bit offset and 24-bit length");
  aigen_raw_slice edge = aigen_raw_slice_make(AIGEN_RAW_SLICE_MAX_OFFSET,
                                              AIGEN_RAW_SLICE_MAX_LENGTH);
  expect(edge.offset == AIGEN_RAW_SLICE_MAX_OFFSET &&
             edge.length == AIGEN_RAW_SLICE_MAX_LENGTH,
         "raw slice edge bounds round trip");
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
  aigen_raw_tile_reader *eof_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema, 4, 4, 8, &eof_reader, error,
                             sizeof error),
         "open no-newline compact lazy reader");
  if (eof_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(eof_reader, 0xFull, error,
                                           sizeof error),
           "set no-newline compact lazy mask");
    aigen_raw_tile eof_tile;
    expect(aigen_raw_tile_next(eof_reader, &eof_tile, error, sizeof error) == 1 &&
               eof_tile.rows == 2 && eof_tile.row_offsets != NULL,
           "no-newline compact lazy row offsets");
  }
  aigen_raw_tile_close(eof_reader);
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

  aigen_raw_tile_reader *tile_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema, 4, 4, 1, &tile_reader, error,
                             sizeof error),
         "open tile reader");
  uint64_t tile_total = 0;
  const char *mapped_base = NULL;
  size_t first_offset = 0;
  size_t first_length = 0;
  if (tile_reader != NULL) {
    aigen_raw_tile tile;
    for (;;) {
      int got = aigen_raw_tile_next(tile_reader, &tile, error, sizeof error);
      expect(got >= 0, "tile next valid");
      if (got <= 0)
        break;
      expect(tile.rows == 1, "tile row count");
      const int32_t *ids = tile.data[1];
      const int64_t *amounts = tile.data[2];
      const int32_t *days = tile.data[3];
      const aigen_raw_slice *names = tile.data[0];
      if (tile_total == 0) {
        mapped_base = tile.base;
        first_offset = names[0].offset;
        first_length = names[0].length;
        expect(ids[0] == 2 && amounts[0] == -1230 && days[0] == 8766,
               "tile first row values");
        expect(names[0].length == 2 &&
                   memcmp(tile.base + names[0].offset, "S2", 2) == 0,
               "tile first row slice");
      } else if (tile_total == 1) {
        expect(ids[0] == 1 && amounts[0] == 575594 && days[0] == 9131,
               "tile second row values");
        expect(names[0].length == 2 &&
                   memcmp(tile.base + names[0].offset, "S1", 2) == 0,
               "tile second row slice");
      }
      tile_total += tile.rows;
    }
    expect(tile_total == 2, "tile total rows");
    expect(aigen_raw_tile_row_bound(tile_reader) >= 2,
           "tile row bound");
    aigen_raw_table *kept = aigen_raw_tile_take_table(tile_reader);
    aigen_raw_tile_close(tile_reader);
    expect(kept != NULL && aigen_raw_rows(kept) == 2,
           "tile mapping handed off");
    if (kept != NULL) {
      const char *kept_base = aigen_raw_base(kept);
      expect(kept_base == mapped_base && first_length == 2 &&
                 memcmp(kept_base + first_offset, "S2", 2) == 0,
             "tile mapping slices survive close");
    }
    aigen_raw_close(kept);
  }
  expect(aigen_raw_tile_open(input_path, schema, 4, 4, 1, &tile_reader, error,
                             sizeof error),
         "open second tile reader");
  aigen_raw_tile_close(tile_reader);
  tile_reader = NULL;

  expect(write_file(input_path, "2\tS2\t-12.30\t1994-01-01\n"
                               "1\tS1\tbad\t1995-01-01\n"),
         "rewrite tile error fixture");
  expect(aigen_raw_tile_open(input_path, schema, 4, 4, 1, &tile_reader, error,
                             sizeof error),
         "open tile error fixture");
  if (tile_reader != NULL) {
    aigen_raw_tile tile;
    expect(aigen_raw_tile_next(tile_reader, &tile, error, sizeof error) == 1,
           "tile error first row");
    expect(aigen_raw_tile_next(tile_reader, &tile, error, sizeof error) < 0,
           "tile second row fails");
    expect(strstr(error, "line 2") != NULL, "tile error keeps global line");
  }
  aigen_raw_tile_close(tile_reader);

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

  expect(write_file(input_path, "-00012\t9223372036854775807\t"
                               "-92233720368547758.08\t2147483647\n"),
         "rewrite extreme numeric fixture");
  static const aigen_raw_column schema4[] = {
      {"id", AIGEN_RAW_I32, 0},
      {"big", AIGEN_RAW_I64, 1},
      {"amount", AIGEN_RAW_DEC2, 2},
      {"max_id", AIGEN_RAW_I32, 3},
  };
  table = NULL;
  expect(aigen_raw_open(input_path, schema4, 4, 4, &table, error,
                         sizeof error),
         "load extreme numeric fixture");
  if (table != NULL && aigen_raw_rows(table) == 1) {
    const int32_t *ids = aigen_raw_i32(table, 0);
    const int64_t *big = aigen_raw_i64(table, 1);
    const int64_t *amounts = aigen_raw_dec2(table, 2);
    expect(ids != NULL && ids[0] == -12, "signed leading-zero i32");
    expect(big != NULL && big[0] == INT64_MAX, "i64 max");
    expect(amounts != NULL && amounts[0] == INT64_MIN, "dec2 min");
  } else {
    expect(0, "extreme numeric fixture shape");
  }
  aigen_raw_close(table);

  expect(write_file(input_path, "2147483648\n"), "rewrite i32 overflow");
  static const aigen_raw_column schema5[] = {{"id", AIGEN_RAW_I32, 0}};
  table = NULL;
  expect(!aigen_raw_open(input_path, schema5, 1, 1, &table, error,
                         sizeof error),
         "reject i32 overflow");
  expect(write_file(input_path, "92233720368547758.09\n"),
         "rewrite dec2 overflow");
  static const aigen_raw_column schema6[] = {{"amount", AIGEN_RAW_DEC2, 0}};
  table = NULL;
  expect(!aigen_raw_open(input_path, schema6, 1, 1, &table, error,
                         sizeof error),
         "reject dec2 overflow");
  expect(write_file(input_path, "1.234\n"), "rewrite dec2 precision");
  table = NULL;
  expect(!aigen_raw_open(input_path, schema6, 1, 1, &table, error,
                         sizeof error),
         "reject dec2 extra fraction digit");

  char large_path[128];
  snprintf(large_path, sizeof large_path, "/tmp/aigen_root_raw_large_%ld.tsv",
           (long)getpid());
  char large_text[4096];
  size_t large_used = 0;
  for (int index = 0; index < 100; ++index)
    large_used += (size_t)snprintf(
        large_text + large_used, sizeof large_text - large_used,
        "%d\trow%03d\t%d.%02d\n", index, index, index, index % 100);
  expect(write_file(large_path, large_text), "write large fixture");
  static const aigen_raw_column schema7[] = {
      {"id", AIGEN_RAW_I32, 0},
      {"name", AIGEN_RAW_STR, 1},
      {"amount", AIGEN_RAW_DEC2, 2},
  };
  table = NULL;
  expect(aigen_raw_open(large_path, schema7, 3, 3, &table, error,
                         sizeof error),
         "load large fixture");
  if (table != NULL && aigen_raw_rows(table) == 100) {
    const int32_t *ids = aigen_raw_i32(table, 0);
    const int64_t *amounts = aigen_raw_dec2(table, 2);
    size_t length = 0;
    const char *last = aigen_raw_text(table, 1, 99, &length);
    expect(ids != NULL && ids[0] == 0 && ids[99] == 99, "large fixture ids");
    expect(amounts != NULL && amounts[0] == 0 && amounts[99] == 9999,
           "large fixture decimals");
    expect(last != NULL && length == 6 && memcmp(last, "row099", 6) == 0,
           "large fixture text");
  } else {
    expect(0, "large fixture rows");
  }
  aigen_raw_close(table);
  unlink(large_path);

  expect(write_file(input_path, ""), "write empty fixture");
  table = NULL;
  expect(aigen_raw_open(input_path, schema7, 3, 3, &table, error,
                        sizeof error),
         "load empty fixture");
  expect(table != NULL && aigen_raw_rows(table) == 0, "empty fixture rows");
  aigen_raw_close(table);

  expect(write_file(input_path, "1\tx\t1.20\r\n2\t\t2.30\r\n"),
         "write crlf fixture");
  table = NULL;
  expect(aigen_raw_open(input_path, schema7, 3, 3, &table, error,
                        sizeof error),
         "load crlf fixture");
  if (table != NULL && aigen_raw_rows(table) == 2) {
    const int64_t *amounts = aigen_raw_dec2(table, 2);
    size_t length = 0;
    const char *empty = aigen_raw_text(table, 1, 1, &length);
    expect(amounts != NULL && amounts[0] == 120 && amounts[1] == 230,
           "crlf numeric rows");
    expect(empty != NULL && length == 0, "crlf empty string field");
  } else {
    expect(0, "crlf fixture shape");
  }
  aigen_raw_close(table);

  static const aigen_raw_column schema8[] = {
      {"id", AIGEN_RAW_I32, 0},
      {"name", AIGEN_RAW_STR, 1},
  };
  expect(write_file(input_path, "1\tx\n2\t"), "write empty last field");
  table = NULL;
  expect(aigen_raw_open(input_path, schema8, 2, 2, &table, error,
                        sizeof error),
         "load empty last field");
  if (table != NULL && aigen_raw_rows(table) == 2) {
    size_t length = 1;
    const char *empty = aigen_raw_text(table, 1, 1, &length);
    expect(empty != NULL && length == 0, "empty last field after tab");
  } else {
    expect(0, "empty last field shape");
  }
  aigen_raw_close(table);

  expect(write_file(input_path, "1\tx\t3.00\t\n"), "write extra delimiter");
  table = NULL;
  expect(!aigen_raw_open(input_path, schema7, 3, 3, &table, error,
                         sizeof error),
         "reject tab after last field");
  expect(write_file(input_path, "1\n2\tx\t3.00\n"), "write early newline");
  table = NULL;
  expect(!aigen_raw_open(input_path, schema7, 3, 3, &table, error,
                         sizeof error),
         "reject early newline");

  expect(write_file(input_path,
                    "0000-01-01\n0000-03-01\n1994-01-02\n2100-12-31\n"
                    "9999-12-31\n"),
         "write date boundary fixture");
  table = NULL;
  expect(aigen_raw_open(input_path, schema3, 1, 1, &table, error,
                        sizeof error),
         "load date boundary fixture");
  if (table != NULL && aigen_raw_rows(table) == 5) {
    const int32_t *days = aigen_raw_date(table, 0);
    expect(days != NULL && days[0] == -719528 && days[1] == -719468 &&
               days[2] == 8767 && days[3] == 47846 && days[4] == 2932896,
           "civil date boundaries");
  } else {
    expect(0, "date boundary shape");
  }
  aigen_raw_close(table);

  expect(write_file(input_path, "1900-01-01\n2101-01-01\n"),
         "write civil table boundary fixture");
  table = NULL;
  expect(aigen_raw_open(input_path, schema3, 1, 1, &table, error,
                        sizeof error),
         "load civil table boundary fixture");
  if (table != NULL && aigen_raw_rows(table) == 2) {
    const int32_t *days = aigen_raw_date(table, 0);
    expect(days != NULL && days[0] == -25567 && days[1] == 47847,
           "civil table boundary dates");
  } else {
    expect(0, "civil table boundary shape");
  }
  aigen_raw_close(table);

  {
    static const char *const bad_dates[] = {
        "19a8-01-01\n", "1998-0a-01\n", "1998-01-0a\n",
        "19\xc3\xa9" "8-01-01\n", "1998-01-0.\n"};
    for (size_t index = 0;
         index < sizeof(bad_dates) / sizeof(bad_dates[0]); ++index) {
      expect(write_file(input_path, bad_dates[index]),
             "write malformed date digits fixture");
      table = NULL;
      int opened = aigen_raw_open(input_path, schema3, 1, 1, &table, error,
                                  sizeof error);
      expect(!opened, "reject malformed date digits");
      if (opened)
        aigen_raw_close(table);
    }
  }

  expect(write_file(input_path, "1\tx\t12\n2\ty\t-0.5\n3\tz\t0.04\n"),
         "write decimal variant fixture");
  table = NULL;
  expect(aigen_raw_open(input_path, schema7, 3, 3, &table, error,
                        sizeof error),
         "load decimal variant fixture");
  if (table != NULL && aigen_raw_rows(table) == 3) {
    const int64_t *amounts = aigen_raw_dec2(table, 2);
    expect(amounts != NULL && amounts[0] == 1200 && amounts[1] == -50 &&
               amounts[2] == 4,
           "decimal integer, negative fraction and two-digit fraction");
  } else {
    expect(0, "decimal variant shape");
  }
  aigen_raw_close(table);

  expect(write_file(input_path,
                    "10\ta\t0.04\n20\tb\t23619.12\n"
                    "30\tc\t7.50\n40\td\t12.00\n"),
         "write lazy fixture");
  aigen_raw_tile_reader *lazy_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema7, 3, 3, 2, &lazy_reader,
                             error, sizeof error),
         "open lazy tile reader");
  if (lazy_reader != NULL) {
    aigen_raw_tile lazy_tile;
    expect(aigen_raw_tile_next(lazy_reader, &lazy_tile, error, sizeof error) ==
               1,
           "lazy first tile");
    expect(aigen_raw_tile_set_lazy(lazy_reader, 1ull << 3u, error,
                                   sizeof error) == 0,
           "reject lazy column mask");
    expect(aigen_raw_tile_set_lazy(lazy_reader, 1ull << 2u, error,
                                   sizeof error),
           "set lazy payload column");
    expect(aigen_raw_tile_next(lazy_reader, &lazy_tile, error, sizeof error) ==
               1,
           "lazy second tile");
    expect(lazy_tile.rows == 2, "lazy tile rows");
    const int32_t *ids = lazy_tile.data[0];
    const aigen_raw_slice *amounts = lazy_tile.data[2];
    expect(ids[0] == 30 && ids[1] == 40, "lazy eager column values");
    expect(amounts[0].length == 4 && amounts[1].length == 5,
           "lazy slice lengths");
    int64_t dense[2] = {0, 0};
    expect(aigen_raw_tile_decode_selected(
               &lazy_tile, 2, AIGEN_RAW_DEC2, NULL, 2, dense, 0, error,
               sizeof error),
           "decode dense lazy rows");
    expect(dense[0] == 750 && dense[1] == 1200,
           "dense lazy decimal values");
    uint64_t selected[2] = {1, 0};
    int64_t sparse[2] = {0, 0};
    expect(aigen_raw_tile_decode_selected(
               &lazy_tile, 2, AIGEN_RAW_DEC2, selected, 2, sparse, 1, error,
               sizeof error),
           "decode sparse lazy rows");
    expect(sparse[0] == 750 && sparse[1] == 1200,
           "sparse lazy decimal values");
    sparse[0] = 0;
    sparse[1] = 0;
    expect(aigen_raw_tile_decode_selected(
               &lazy_tile, 2, AIGEN_RAW_DEC2, selected, 1, sparse, 1, error,
               sizeof error),
           "decode one sparse row");
    expect(sparse[0] == 0 && sparse[1] == 1200,
           "single sparse lazy row writes physical slot");
    expect(aigen_raw_tile_decode_selected(
               &lazy_tile, 3, AIGEN_RAW_DEC2, NULL, 1, sparse, 0, error,
               sizeof error) == 0,
           "reject missing lazy column");
  }
  aigen_raw_tile_close(lazy_reader);
  expect(write_file(input_path, "1\tx\tbad\n2\ty\t2.00\n"),
         "write lazy error fixture");
  lazy_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema7, 3, 3, 1, &lazy_reader,
                             error, sizeof error),
         "open lazy error reader");
  if (lazy_reader != NULL) {
    aigen_raw_tile lazy_tile;
    expect(aigen_raw_tile_set_lazy(lazy_reader, 1ull << 2u, error,
                                   sizeof error),
           "lazy error mask");
    expect(aigen_raw_tile_next(lazy_reader, &lazy_tile, error, sizeof error) ==
               1,
           "lazy parse defers payload validation");
    int64_t value = 0;
    expect(aigen_raw_tile_decode_selected(
               &lazy_tile, 2, AIGEN_RAW_DEC2, NULL, 1, &value, 0, error,
               sizeof error) == 0,
           "decode rejects invalid deferred payload");
    expect(strstr(error, "lazy column") != NULL,
           "lazy decode error identifies column");
  }
  aigen_raw_tile_close(lazy_reader);

  expect(write_file(input_path,
                    "10\ta\t0.04\n20\tb\t23619.12\n"
                    "30\tc\t7.50\n40\td\t12.00\n"),
         "write compact lazy fixture");
  aigen_raw_tile_reader *compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema7, 3, 3, 2, &compact_reader,
                             error, sizeof error),
         "open compact lazy reader");
  if (compact_reader != NULL) {
    expect(!aigen_raw_tile_set_lazy_compact(compact_reader, 1ull << 3u, error,
                                            sizeof error),
           "reject compact lazy column mask");
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0x7ull, error,
                                           sizeof error),
           "set compact lazy columns");
    aigen_raw_tile compact_tile;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1,
           "compact lazy tile one");
    expect(compact_tile.rows == 2 && compact_tile.compact_lazy == 1 &&
               compact_tile.row_offsets != NULL &&
               compact_tile.column_field != NULL,
           "compact lazy tile metadata");
    expect(((uintptr_t)compact_tile.data[0] & 63u) == 0 &&
               ((uintptr_t)compact_tile.data[1] & 63u) == 0 &&
               ((uintptr_t)compact_tile.data[2] & 63u) == 0,
           "scan buffer columns are 64-byte aligned");
    const void *scan_buffer0 = compact_tile.data[0];
    uint64_t picks[2] = {1, 0};
    int32_t ids[2] = {0, 0};
    aigen_raw_slice names[2] = {{0, 0}, {0, 0}};
    int64_t amounts[2] = {0, 0};
    expect(aigen_raw_tile_decode_selected(
               &compact_tile, 0, AIGEN_RAW_I32, picks, 2, ids, 1, error,
               sizeof error) &&
               ids[0] == 10 && ids[1] == 20,
           "compact lazy sparse id decode");
    expect(aigen_raw_tile_decode_selected(
               &compact_tile, 1, AIGEN_RAW_STR, picks, 2, names, 1, error,
               sizeof error) &&
               names[0].length == 1 &&
               memcmp(compact_tile.base + names[0].offset, "a", 1) == 0 &&
               names[1].length == 1 &&
               memcmp(compact_tile.base + names[1].offset, "b", 1) == 0,
           "compact lazy sparse name decode");
    expect(aigen_raw_tile_decode_selected(
               &compact_tile, 2, AIGEN_RAW_DEC2, picks, 2, amounts, 1, error,
               sizeof error) &&
               amounts[0] == 4 && amounts[1] == 2361912,
           "compact lazy sparse decimal decode");
    int32_t multi_ids[2] = {0, 0};
    aigen_raw_slice multi_names[2] = {{0, 0}, {0, 0}};
    int64_t multi_amounts[2] = {0, 0};
    aigen_raw_decode_target multi_targets[3] = {
        {0, AIGEN_RAW_I32, multi_ids},
        {1, AIGEN_RAW_STR, multi_names},
        {2, AIGEN_RAW_DEC2, multi_amounts}};
    expect(aigen_raw_tile_decode_selected_multi(
               &compact_tile, picks, 2, multi_targets, 3, 1, error,
               sizeof error) &&
               multi_ids[0] == 10 && multi_ids[1] == 20 &&
               multi_amounts[0] == 4 && multi_amounts[1] == 2361912 &&
               multi_names[0].length == 1 && multi_names[1].length == 1 &&
               memcmp(compact_tile.base + multi_names[0].offset, "a", 1) == 0 &&
               memcmp(compact_tile.base + multi_names[1].offset, "b", 1) == 0,
           "compact lazy multi sparse decode");
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1,
           "compact lazy tile two");
    expect(compact_tile.data[0] == scan_buffer0,
           "scan buffer reused across tiles");
    int32_t ids2[2] = {0, 0};
    int64_t amounts2[2] = {0, 0};
    expect(aigen_raw_tile_decode_selected(
               &compact_tile, 0, AIGEN_RAW_I32, NULL, 2, ids2, 0, error,
               sizeof error) &&
               ids2[0] == 30 && ids2[1] == 40,
           "compact lazy dense id decode");
    expect(aigen_raw_tile_decode_selected(
               &compact_tile, 2, AIGEN_RAW_DEC2, NULL, 2, amounts2, 0, error,
               sizeof error) &&
               amounts2[0] == 750 && amounts2[1] == 1200,
           "compact lazy dense decimal decode");
    int32_t multi_ids2[2] = {0, 0};
    int64_t multi_amounts2[2] = {0, 0};
    aigen_raw_decode_target dense_targets[2] = {
        {0, AIGEN_RAW_I32, multi_ids2},
        {2, AIGEN_RAW_DEC2, multi_amounts2}};
    expect(aigen_raw_tile_decode_selected_multi(
               &compact_tile, NULL, 2, dense_targets, 2, 0, error,
               sizeof error) &&
               multi_ids2[0] == 30 && multi_ids2[1] == 40 &&
               multi_amounts2[0] == 750 && multi_amounts2[1] == 1200,
           "compact lazy multi dense decode");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "1\tx\t1.20\r\n2\t\t2.30\r\n"),
         "write compact lazy crlf fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema7, 3, 3, 2, &compact_reader,
                             error, sizeof error),
         "open compact lazy crlf reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0x7ull, error,
                                           sizeof error),
           "set compact lazy crlf columns");
    aigen_raw_tile compact_tile;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1,
           "compact lazy crlf tile");
    int64_t amounts[2] = {0, 0};
    aigen_raw_slice names[2] = {{0, 0}, {0, 0}};
    expect(aigen_raw_tile_decode_selected(
               &compact_tile, 2, AIGEN_RAW_DEC2, NULL, 2, amounts, 0, error,
               sizeof error) &&
               amounts[0] == 120 && amounts[1] == 230,
           "compact lazy crlf decimal values");
    expect(aigen_raw_tile_decode_selected(
               &compact_tile, 1, AIGEN_RAW_STR, NULL, 2, names, 0, error,
               sizeof error) &&
               names[1].length == 0,
           "compact lazy crlf empty name");
    int64_t multi_amounts[2] = {0, 0};
    aigen_raw_slice multi_names[2] = {{0, 0}, {0, 0}};
    aigen_raw_decode_target crlf_targets[2] = {
        {1, AIGEN_RAW_STR, multi_names},
        {2, AIGEN_RAW_DEC2, multi_amounts}};
    expect(aigen_raw_tile_decode_selected_multi(
               &compact_tile, NULL, 2, crlf_targets, 2, 0, error,
               sizeof error) &&
               multi_amounts[0] == 120 && multi_amounts[1] == 230 &&
               multi_names[1].length == 0,
           "compact lazy crlf multi decode");
  }
  aigen_raw_tile_close(compact_reader);


  static const aigen_raw_column compact_str_schema[] = {
      {"skip", AIGEN_RAW_STR, 0},
      {"c2", AIGEN_RAW_STR, 2},
      {"c4", AIGEN_RAW_STR, 4},
  };
  expect(write_file(input_path,
                    "head\tx\tfirst\ty\tone\tz\r\n"
                    "000000000000000000000000000000000000000000000000000000000000000000000000000000\tbb\tsecond\tdd\ttwo\tff\n"
                    "a\tb\tthird\tc\tthree\td\n"),
         "write compact string slice fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, compact_str_schema, 3, 6, 1,
                             &compact_reader, error, sizeof error),
         "open compact string slice reader");
  if (compact_reader != NULL) {
    aigen_raw_tile compact_tile;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 1,
           "compact string first generic tile");
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 1ull << 0u, error,
                                           sizeof error),
           "set compact string lazy mask");
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 1 && compact_tile.compact_lazy == 1,
           "compact string long skip tile");
    const aigen_raw_slice *c2 =
        (const aigen_raw_slice *)compact_tile.data[1];
    const aigen_raw_slice *c4 =
        (const aigen_raw_slice *)compact_tile.data[2];
    expect(c2 != NULL && c2[0].length == 6 &&
               memcmp(compact_tile.base + c2[0].offset, "second", 6) == 0 &&
               c4 != NULL && c4[0].length == 3 &&
               memcmp(compact_tile.base + c4[0].offset, "two", 3) == 0,
           "compact string skips long prefix and trailing fields");
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 1,
           "compact string third tile");
    c2 = (const aigen_raw_slice *)compact_tile.data[1];
    c4 = (const aigen_raw_slice *)compact_tile.data[2];
    expect(c2 != NULL && c2[0].length == 5 &&
               memcmp(compact_tile.base + c2[0].offset, "third", 5) == 0 &&
               c4 != NULL && c4[0].length == 5 &&
               memcmp(compact_tile.base + c4[0].offset, "three", 5) == 0,
           "compact string next row slices");
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 0,
           "compact string reaches eof");
  }
  aigen_raw_tile_close(compact_reader);

  static const aigen_raw_column compact_last_schema[] = {
      {"skip", AIGEN_RAW_STR, 0},
      {"last", AIGEN_RAW_STR, 1},
  };
  expect(write_file(input_path, "skip\tvalue\r\nskip2\tvalue2\n"),
         "write compact string last fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, compact_last_schema, 2, 2, 1,
                             &compact_reader, error, sizeof error),
         "open compact string last reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 1ull << 0u, error,
                                           sizeof error),
           "set compact string last mask");
    aigen_raw_tile compact_tile;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 1,
           "compact string last first tile");
    const aigen_raw_slice *last_col =
        (const aigen_raw_slice *)compact_tile.data[1];
    expect(last_col != NULL && last_col[0].length == 5 &&
               memcmp(compact_tile.base + last_col[0].offset, "value", 5) == 0,
           "compact string last strips cr at row end");
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 1,
           "compact string last second tile");
    last_col = (const aigen_raw_slice *)compact_tile.data[1];
    expect(last_col != NULL && last_col[0].length == 6 &&
               memcmp(compact_tile.base + last_col[0].offset, "value2", 6) == 0,
           "compact string last second value");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "onlyone\n"),
         "write compact string error fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, compact_last_schema, 2, 2, 4,
                             &compact_reader, error, sizeof error),
         "open compact string error reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 1ull << 0u, error,
                                           sizeof error),
           "set compact string error mask");
    aigen_raw_tile compact_tile;
    error[0] = 0;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == -1 &&
               strstr(error, "wrong field count") != NULL,
           "compact string rejects short row");
  }
  aigen_raw_tile_close(compact_reader);

  static const aigen_raw_column single_date_mid_schema[] = {
      {"c0", AIGEN_RAW_STR, 0},
      {"day", AIGEN_RAW_DATE, 1},
      {"c2", AIGEN_RAW_STR, 2},
      {"c3", AIGEN_RAW_DEC2, 3},
  };
  expect(write_file(input_path,
                    "a\t1992-01-01\tx\t12.34\r\n"
                    "long-long-long-long-long-long-long-long-long-long\t1993-02-03\tfoo\t56.78\n"
                    "c\t1994-03-04\tb\t9.00"),
         "write compact single date middle fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, single_date_mid_schema, 4, 4, 2,
                             &compact_reader, error, sizeof error),
         "open compact single date middle reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0xdull, error,
                                           sizeof error),
           "set compact single date middle lazy columns");
    aigen_raw_tile compact_tile;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 2 && compact_tile.compact_lazy == 1,
           "compact single date middle first tile");
    const int32_t *days = (const int32_t *)compact_tile.data[1];
    expect(days != NULL && days[0] == 8035 && days[1] == 8434 &&
               compact_tile.row_offsets != NULL &&
               compact_tile.row_offsets[0] == 0 &&
               compact_tile.row_offsets[1] == 22,
           "compact single date middle values and offsets");
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 1,
           "compact single date middle eof partial tile");
    days = (const int32_t *)compact_tile.data[1];
    expect(days != NULL && days[0] == 8828,
           "compact single date middle eof partial date");
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 0,
           "compact single date middle reaches eof");
  }
  aigen_raw_tile_close(compact_reader);

  static const aigen_raw_column single_date_last_schema[] = {
      {"c0", AIGEN_RAW_STR, 0},
      {"c1", AIGEN_RAW_STR, 1},
      {"c2", AIGEN_RAW_STR, 2},
      {"day", AIGEN_RAW_DATE, 3},
  };
  expect(write_file(input_path,
                    "a\tbb\tccc\t1995-12-31\r\n"
                    "dddd\te\tf\t1996-01-01\n"
                    "g\th\ti\t1996-02-02"),
         "write compact single date last fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, single_date_last_schema, 4, 4, 2,
                             &compact_reader, error, sizeof error),
         "open compact single date last reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0x7ull, error,
                                           sizeof error),
           "set compact single date last lazy columns");
    aigen_raw_tile compact_tile;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 2,
           "compact single date last first tile");
    const int32_t *days = (const int32_t *)compact_tile.data[3];
    expect(days != NULL && days[0] == 9495 && days[1] == 9496,
           "compact single date last strips cr and parses rows");
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 1,
           "compact single date last eof partial tile");
    days = (const int32_t *)compact_tile.data[3];
    expect(days != NULL && days[0] == 9528,
           "compact single date last eof partial date");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "x\tbad\ty\tz\n"),
         "write compact single date parse error fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, single_date_mid_schema, 4, 4, 4,
                             &compact_reader, error, sizeof error),
         "open compact single date parse error reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0xdull, error,
                                           sizeof error),
           "set compact single date parse error lazy columns");
    aigen_raw_tile compact_tile;
    error[0] = 0;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == -1 &&
               strstr(error, "date") != NULL,
           "compact single date rejects invalid date");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "x\t1992-01-01\ty"),
         "write compact single date field error fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, single_date_mid_schema, 4, 4, 4,
                             &compact_reader, error, sizeof error),
         "open compact single date field error reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0xdull, error,
                                           sizeof error),
           "set compact single date field error lazy columns");
    aigen_raw_tile compact_tile;
    error[0] = 0;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == -1 &&
               strstr(error, "wrong field count") != NULL,
           "compact single date rejects short row");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "x\t1992-01-01\ty\nz\nw\n"),
         "write compact single date wrong delimiter fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, single_date_mid_schema, 4, 4, 4,
                             &compact_reader, error, sizeof error),
         "open compact single date wrong delimiter reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0xdull, error,
                                           sizeof error),
           "set compact single date wrong delimiter lazy columns");
    aigen_raw_tile compact_tile;
    error[0] = 0;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == -1 &&
               strstr(error, "wrong field count") != NULL,
           "compact single date rejects short delimiter row");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "x\t1992-01-01\n"),
         "write compact single date missing active tab fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, single_date_mid_schema, 4, 4, 4,
                             &compact_reader, error, sizeof error),
         "open compact single date missing active tab reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0xdull, error,
                                           sizeof error),
           "set compact single date missing active tab lazy columns");
    aigen_raw_tile compact_tile;
    error[0] = 0;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == -1 &&
               strstr(error, "wrong field count") != NULL,
           "compact single date rejects newline after active field");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "x\ty\tz\t1992-01-01\textra\n"),
         "write compact single date last tab delimiter fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, single_date_last_schema, 4, 4, 4,
                             &compact_reader, error, sizeof error),
         "open compact single date last tab delimiter reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0x7ull, error,
                                           sizeof error),
           "set compact single date last tab delimiter lazy columns");
    aigen_raw_tile compact_tile;
    error[0] = 0;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == -1 &&
               strstr(error, "wrong field count") != NULL,
           "compact single date rejects tab after last active field");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "x\t1992-01-01\ty\tz\tw\n"),
         "write compact single date trailing tab delimiter fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, single_date_mid_schema, 4, 4, 4,
                             &compact_reader, error, sizeof error),
         "open compact single date trailing tab delimiter reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0xdull, error,
                                           sizeof error),
           "set compact single date trailing tab delimiter lazy columns");
    aigen_raw_tile compact_tile;
    error[0] = 0;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == -1 &&
               strstr(error, "wrong field count") != NULL,
           "compact single date rejects tab at trailing row end");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path,
                    "a\t1992-01-01\tx\t1.00\n"
                    "b\t1993-02-03\ty\t2.00\n"),
         "write compact single date exact tile boundary fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, single_date_mid_schema, 4, 4, 2,
                             &compact_reader, error, sizeof error),
         "open compact single date exact tile boundary reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0xdull, error,
                                           sizeof error),
           "set compact single date exact tile boundary lazy columns");
    aigen_raw_tile compact_tile;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 2,
           "compact single date exact tile boundary full tile");
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 0,
           "compact single date exact tile boundary reaches eof");
  }
  aigen_raw_tile_close(compact_reader);

  static const aigen_raw_column compact_ship_schema[] = {
      {"orderkey", AIGEN_RAW_I32, 0},
      {"mode", AIGEN_RAW_STR, 1},
      {"shipdate", AIGEN_RAW_DATE, 2},
      {"commitdate", AIGEN_RAW_DATE, 3},
      {"receiptdate", AIGEN_RAW_DATE, 4},
  };
  expect(write_file(input_path,
                    "1\tMAIL\t1996-01-04\t1996-02-06\t1996-01-12\r\n"
                    "22\tSHIP\t1996-03-05\t1996-04-07\t1996-03-15\n"
                    "333\tAIR\t1996-05-06\t1996-06-08\t1996-05-16"),
         "write compact ship date3 fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, compact_ship_schema, 5, 5, 2,
                             &compact_reader, error, sizeof error),
         "open compact ship date3 reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 1ull, error,
                                           sizeof error),
           "set compact ship date3 lazy orderkey");
    aigen_raw_tile compact_tile;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 2 && compact_tile.compact_lazy == 1 &&
               compact_tile.field_count == 5,
           "compact ship date3 first tile");
    const aigen_raw_slice *modes =
        (const aigen_raw_slice *)compact_tile.data[1];
    const int32_t *shipdates = (const int32_t *)compact_tile.data[2];
    const int32_t *commitdates = (const int32_t *)compact_tile.data[3];
    const int32_t *receiptdates = (const int32_t *)compact_tile.data[4];
    expect(modes != NULL && modes[0].length == 4 &&
               memcmp(compact_tile.base + modes[0].offset, "MAIL", 4) == 0 &&
               modes[1].length == 4 &&
               memcmp(compact_tile.base + modes[1].offset, "SHIP", 4) == 0 &&
               shipdates != NULL && shipdates[0] == 9499 &&
               shipdates[1] == 9560 && commitdates != NULL &&
               commitdates[0] == 9532 && commitdates[1] == 9593 &&
               receiptdates != NULL && receiptdates[0] == 9507 &&
               receiptdates[1] == 9570 &&
               compact_tile.row_offsets != NULL &&
               compact_tile.row_offsets[0] == 0 &&
               compact_tile.row_offsets[1] == 41,
           "compact ship date3 slices dates and offsets");
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1 &&
               compact_tile.rows == 1,
           "compact ship date3 eof partial tile");
    shipdates = (const int32_t *)compact_tile.data[2];
    expect(shipdates != NULL && shipdates[0] == 9622,
           "compact ship date3 eof partial date");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "1\tMAIL\tbad\t1996-02-06\t1996-01-12\n"),
         "write compact ship date3 parse error fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, compact_ship_schema, 5, 5, 4,
                             &compact_reader, error, sizeof error),
         "open compact ship date3 parse error reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 1ull, error,
                                           sizeof error),
           "set compact ship date3 parse error lazy column");
    aigen_raw_tile compact_tile;
    error[0] = 0;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == -1 &&
               strstr(error, "date") != NULL,
           "compact ship date3 rejects invalid date");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "1\tMAIL\t1996-01-04\t1996-02-06\n"),
         "write compact ship date3 field error fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, compact_ship_schema, 5, 5, 4,
                             &compact_reader, error, sizeof error),
         "open compact ship date3 field error reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 1ull, error,
                                           sizeof error),
           "set compact ship date3 field error lazy column");
    aigen_raw_tile compact_tile;
    error[0] = 0;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == -1 &&
               strstr(error, "wrong field count") != NULL,
           "compact ship date3 rejects short row");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "1\tMAIL\t1996-01-04\t1996-02-06\t1996-01-12\textra\n"),
         "write compact ship date3 wrong delimiter fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, compact_ship_schema, 5, 5, 4,
                             &compact_reader, error, sizeof error),
         "open compact ship date3 wrong delimiter reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 1ull, error,
                                           sizeof error),
           "set compact ship date3 wrong delimiter lazy column");
    aigen_raw_tile compact_tile;
    error[0] = 0;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == -1 &&
               strstr(error, "wrong field count") != NULL,
           "compact ship date3 rejects trailing field");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path,
                    "1\t0123456789abcdefghijklmnop\t12.34\n"
                    "2\tsecond-long-name-abcdefghij\t56.78\n"),
         "write compact lazy long fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema7, 3, 3, 2, &compact_reader,
                             error, sizeof error),
         "open compact lazy long reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 0x7ull, error,
                                           sizeof error),
           "set compact lazy long columns");
    aigen_raw_tile compact_tile;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1,
           "compact lazy long tile one");
    uint64_t picks[1] = {1};
    int32_t long_ids[2] = {0, 0};
    aigen_raw_slice long_names[2] = {{0, 0}, {0, 0}};
    int64_t long_amounts[2] = {0, 0};
    aigen_raw_decode_target long_targets[3] = {
        {0, AIGEN_RAW_I32, long_ids},
        {1, AIGEN_RAW_STR, long_names},
        {2, AIGEN_RAW_DEC2, long_amounts}};
    expect(aigen_raw_tile_decode_selected_multi(
               &compact_tile, picks, 1, long_targets, 3, 1, error,
               sizeof error) &&
               long_ids[1] == 2 && long_names[1].length == 27 &&
               memcmp(compact_tile.base + long_names[1].offset,
                      "second-long-name-abcdefghij", 27) == 0 &&
               long_amounts[1] == 5678,
           "compact lazy long-row vector decode");
    aigen_raw_tile_close(compact_reader);
  }

  expect(write_file(input_path, "1\tx\tbad\n2\ty\t2.00\n"),
         "write compact lazy error fixture");
  compact_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema7, 3, 3, 1, &compact_reader,
                             error, sizeof error),
         "open compact lazy error reader");
  if (compact_reader != NULL) {
    expect(aigen_raw_tile_set_lazy_compact(compact_reader, 1ull << 2u, error,
                                           sizeof error),
           "set compact lazy error mask");
    aigen_raw_tile compact_tile;
    expect(aigen_raw_tile_next(compact_reader, &compact_tile, error,
                               sizeof error) == 1,
           "compact lazy defers payload parse");
    int64_t value = 0;
    expect(aigen_raw_tile_decode_selected(
               &compact_tile, 2, AIGEN_RAW_DEC2, NULL, 1, &value, 0, error,
               sizeof error) == 0 &&
               strstr(error, "lazy column") != NULL,
           "compact lazy rejects invalid deferred payload");
    int64_t multi_value[2] = {0, 0};
    aigen_raw_decode_target bad_target = {2, AIGEN_RAW_DEC2, multi_value};
    error[0] = '\0';
    expect(!aigen_raw_tile_decode_selected_multi(
               &compact_tile, NULL, 2, &bad_target, 1, 0, error,
               sizeof error) &&
               strstr(error, "lazy column") != NULL,
           "compact lazy multi rejects invalid deferred payload");
  }
  aigen_raw_tile_close(compact_reader);

  expect(write_file(input_path, "1\ta\t2.00\n2\tb\t3.00\n3\tc\t4.00\n"),
         "write skip fixture");
  table = NULL;
  expect(!aigen_raw_open_skip(input_path, schema7, 3, 3, 1ull << 3u, &table,
                              error, sizeof error),
         "reject invalid skip mask");
  table = NULL;
  expect(aigen_raw_open_skip(input_path, schema7, 3, 3, 1ull << 1u, &table,
                             error, sizeof error),
         "load skipped column fixture");
  if (table != NULL && aigen_raw_rows(table) == 3) {
    const int32_t *ids = aigen_raw_i32(table, 0);
    const int64_t *amounts = aigen_raw_dec2(table, 2);
    expect(ids != NULL && ids[0] == 1 && ids[2] == 3,
           "skip fixture keeps projected columns");
    expect(amounts != NULL && amounts[0] == 200 && amounts[2] == 400,
           "skip fixture keeps decimal column");
    expect(aigen_raw_data(table, 1) == NULL,
           "skipped column allocates no values");
    size_t length = 1;
    expect(aigen_raw_text(table, 1, 0, &length) == NULL && length == 0,
           "skipped column has no string slice");
  } else {
    expect(0, "skip fixture shape");
  }
  aigen_raw_close(table);
  lazy_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema7, 3, 3, 1, &lazy_reader,
                             error, sizeof error),
         "open skip tile reader");
  if (lazy_reader != NULL) {
    aigen_raw_tile skip_tile;
    expect(!aigen_raw_tile_skip_columns(lazy_reader, 1ull << 3u, error,
                                        sizeof error),
           "reject invalid tile skip mask");
    expect(aigen_raw_tile_skip_columns(lazy_reader, 1ull << 1u, error,
                                       sizeof error),
           "skip tile column");
    expect(aigen_raw_tile_next(lazy_reader, &skip_tile, error, sizeof error) ==
               1,
           "skip tile next");
    const int32_t *ids = skip_tile.data[0];
    const int64_t *amounts = skip_tile.data[2];
    expect(ids != NULL && ids[0] == 1 && amounts != NULL && amounts[0] == 200,
           "skip tile keeps projected fields");
  }
  aigen_raw_tile_close(lazy_reader);

  expect(write_file(input_path,
                    "10\ta\t0.04\n20\tb\t23619.12\n"
                    "30\tc\t7.50\n40\td\t12.00\n"),
         "write raw filter fixture");
  aigen_raw_tile_reader *filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema7, 3, 3, 2, &filter_reader,
                             error, sizeof error),
         "open raw filter tile reader");
  if (filter_reader != NULL) {
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.leaf_count = 2;
    filter.leaf[0].column = 0;
    filter.leaf[0].type = AIGEN_RAW_I32;
    filter.leaf[0].op = AIGEN_RAW_FILTER_GE;
    filter.leaf[0].constant = 20;
    filter.leaf[1].column = 2;
    filter.leaf[1].type = AIGEN_RAW_DEC2;
    filter.leaf[1].op = AIGEN_RAW_FILTER_LE;
    filter.leaf[1].constant = 800;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set raw tile filter");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 1,
           "raw filter yields compact tile");
    expect(filtered_tile.rows == 1 && aigen_raw_tile_input_rows(filter_reader) == 4,
           "raw filter keeps one of four input rows");
    if (filtered_tile.rows == 1) {
      const aigen_raw_slice *id_slice = filtered_tile.data[0];
      const aigen_raw_slice *amount_slice = filtered_tile.data[2];
      expect(id_slice[0].length == 2 &&
                 memcmp(filtered_tile.base + id_slice[0].offset, "30", 2) ==
                     0,
             "raw filter keeps row slice");
      int32_t id = 0;
      int64_t amount = 0;
      expect(aigen_raw_tile_decode_selected(&filtered_tile, 0, AIGEN_RAW_I32,
                                            NULL, 1, &id, 0, error,
                                            sizeof error) &&
                 id == 30,
             "raw filter decodes kept id");
      expect(amount_slice[0].length == 4 &&
                 aigen_raw_tile_decode_selected(
                     &filtered_tile, 2, AIGEN_RAW_DEC2, NULL, 1, &amount, 0,
                     error, sizeof error) &&
                 amount == 750,
             "raw filter decodes kept decimal");
    }
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 0,
           "raw filter reaches end of file");
  }
  aigen_raw_tile_close(filter_reader);
  expect(write_file(input_path,
                    "10\ta\t0.04\n20\tb\t23619.12\n"
                    "30\tc\t7.50\n40\td\t12.00\n"),
         "write runtime raw filter fixture");
  filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema7, 3, 3, 2, &filter_reader,
                             error, sizeof error),
         "open runtime raw filter reader");
  if (filter_reader != NULL) {
    uint64_t runtime_bits = (1ull << 10u) | (1ull << 20u);
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.runtime_bits = &runtime_bits;
    filter.runtime_min = 20;
    filter.runtime_max = 40;
    filter.runtime_column = 0;
    filter.runtime_active = 1;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set runtime raw filter");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 1,
           "runtime raw filter yields compact tile");
    expect(filtered_tile.rows == 2 &&
               aigen_raw_tile_input_rows(filter_reader) == 4,
           "runtime raw filter keeps bitmap members");
    if (filtered_tile.rows == 2) {
      const aigen_raw_slice *ids = filtered_tile.data[0];
      expect(ids[0].length == 2 &&
                 memcmp(filtered_tile.base + ids[0].offset, "30", 2) == 0 &&
                 ids[1].length == 2 &&
                 memcmp(filtered_tile.base + ids[1].offset, "40", 2) == 0,
             "runtime raw filter keeps exact row slices");
    }
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 0,
           "runtime raw filter reaches end of file");
  }
  aigen_raw_tile_close(filter_reader);
  expect(write_file(input_path,
                    "x\ty\t30\nx\ty\t-5\nx\ty\t20\r\nx\ty\t10\n"),
         "write runtime last field fixture");
  static const aigen_raw_column last_schema[] = {
      {"id", AIGEN_RAW_I32, 2},
  };
  filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, last_schema, 1, 3, 2,
                             &filter_reader, error, sizeof error),
         "open runtime last field reader");
  if (filter_reader != NULL) {
    uint64_t runtime_bits = (1ull << 0u) | (1ull << 20u);
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.runtime_bits = &runtime_bits;
    filter.runtime_min = 10;
    filter.runtime_max = 30;
    filter.runtime_column = 0;
    filter.runtime_active = 1;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set runtime last field filter");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 1,
           "runtime last field yields compact tile");
    expect(filtered_tile.rows == 2 &&
               aigen_raw_tile_input_rows(filter_reader) == 4,
           "runtime last field filters and strips cr");
    if (filtered_tile.rows == 2) {
      int32_t ids[2] = {0, 0};
      expect(aigen_raw_tile_decode_selected(&filtered_tile, 0, AIGEN_RAW_I32,
                                            NULL, 2, ids, 0, error,
                                            sizeof error) &&
                 ids[0] == 30 && ids[1] == 10,
             "runtime last field prepares kept slices");
    }
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 0,
           "runtime last field reaches end of file");
  }
  aigen_raw_tile_close(filter_reader);
  char long_runtime_row[512];
  int long_used = snprintf(long_runtime_row, sizeof long_runtime_row, "40\t");
  for (int index = 0; index < 160; ++index)
    long_runtime_row[long_used++] = 'x';
  snprintf(long_runtime_row + long_used, sizeof long_runtime_row - long_used,
           "\tend\n50\ty\t7\n");
  expect(write_file(input_path, long_runtime_row),
         "write runtime long row fixture");
  static const aigen_raw_column first_schema[] = {
      {"id", AIGEN_RAW_I32, 0},
  };
  filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, first_schema, 1, 3, 2,
                             &filter_reader, error, sizeof error),
         "open runtime long row reader");
  if (filter_reader != NULL) {
    uint64_t runtime_bits = 1ull << 50u;
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.runtime_bits = &runtime_bits;
    filter.runtime_min = 0;
    filter.runtime_max = 100;
    filter.runtime_column = 0;
    filter.runtime_active = 1;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set runtime long row filter");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 1,
           "runtime long row yields compact tile");
    expect(filtered_tile.rows == 1 &&
               aigen_raw_tile_input_rows(filter_reader) == 2,
           "runtime long rejected row skips across chunks");
    if (filtered_tile.rows == 1) {
      int32_t id = 0;
      expect(aigen_raw_tile_decode_selected(&filtered_tile, 0, AIGEN_RAW_I32,
                                            NULL, 1, &id, 0, error,
                                            sizeof error) &&
                 id == 50,
             "runtime long row keeps following key");
    }
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 0,
           "runtime long row reaches end of file");
  }
  aigen_raw_tile_close(filter_reader);
  expect(write_file(input_path, "10\t20\t1994-01-01\t5.00\n"),
         "write raw filter op fixture");
  static const aigen_raw_column op_schema[] = {
      {"big", AIGEN_RAW_I64, 0},
      {"id", AIGEN_RAW_I32, 1},
      {"day", AIGEN_RAW_DATE, 2},
      {"amount", AIGEN_RAW_DEC2, 3},
  };
  filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, op_schema, 4, 4, 4,
                             &filter_reader, error, sizeof error),
         "open raw filter op reader");
  if (filter_reader != NULL) {
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.leaf_count = 6;
    filter.leaf[0].column = 0;
    filter.leaf[0].type = AIGEN_RAW_I64;
    filter.leaf[0].op = AIGEN_RAW_FILTER_EQ;
    filter.leaf[0].constant = 10;
    filter.leaf[1].column = 0;
    filter.leaf[1].type = AIGEN_RAW_I64;
    filter.leaf[1].op = AIGEN_RAW_FILTER_NE;
    filter.leaf[1].constant = 11;
    filter.leaf[2].column = 0;
    filter.leaf[2].type = AIGEN_RAW_I64;
    filter.leaf[2].op = AIGEN_RAW_FILTER_GT;
    filter.leaf[2].constant = 9;
    filter.leaf[3].column = 1;
    filter.leaf[3].type = AIGEN_RAW_I32;
    filter.leaf[3].op = AIGEN_RAW_FILTER_LT;
    filter.leaf[3].constant = 30;
    filter.leaf[4].column = 2;
    filter.leaf[4].type = AIGEN_RAW_DATE;
    filter.leaf[4].op = AIGEN_RAW_FILTER_GE;
    filter.leaf[4].constant = 8766;
    filter.leaf[5].column = 3;
    filter.leaf[5].type = AIGEN_RAW_DEC2;
    filter.leaf[5].op = AIGEN_RAW_FILTER_LE;
    filter.leaf[5].constant = 600;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set raw filter op filter");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 1,
           "raw filter op yields compact tile");
    expect(filtered_tile.rows == 1 &&
               aigen_raw_tile_input_rows(filter_reader) == 1,
           "raw filter op keeps matching row");
    if (filtered_tile.rows == 1) {
      int64_t big = 0;
      expect(aigen_raw_tile_decode_selected(&filtered_tile, 0, AIGEN_RAW_I64,
                                            NULL, 1, &big, 0, error,
                                            sizeof error) &&
                 big == 10,
             "raw filter op decodes kept i64");
    }
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 0,
           "raw filter op reaches end of file");
  }
  aigen_raw_tile_close(filter_reader);
  expect(write_file(input_path, "10\t20\t1994-01-01\t5.00\n"),
         "write raw filter range fixture");
  filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, op_schema, 4, 4, 4,
                             &filter_reader, error, sizeof error),
         "open raw filter range reader");
  if (filter_reader != NULL) {
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.leaf_count = 8;
    filter.leaf[0].column = 0;
    filter.leaf[0].type = AIGEN_RAW_I64;
    filter.leaf[0].op = AIGEN_RAW_FILTER_EQ;
    filter.leaf[0].constant = 10;
    filter.leaf[1].column = 0;
    filter.leaf[1].type = AIGEN_RAW_I64;
    filter.leaf[1].op = AIGEN_RAW_FILTER_GE;
    filter.leaf[1].constant = 0;
    filter.leaf[2].column = 1;
    filter.leaf[2].type = AIGEN_RAW_I32;
    filter.leaf[2].op = AIGEN_RAW_FILTER_GT;
    filter.leaf[2].constant = 19;
    filter.leaf[3].column = 1;
    filter.leaf[3].type = AIGEN_RAW_I32;
    filter.leaf[3].op = AIGEN_RAW_FILTER_LE;
    filter.leaf[3].constant = 20;
    filter.leaf[4].column = 2;
    filter.leaf[4].type = AIGEN_RAW_DATE;
    filter.leaf[4].op = AIGEN_RAW_FILTER_GE;
    filter.leaf[4].constant = 8766;
    filter.leaf[5].column = 2;
    filter.leaf[5].type = AIGEN_RAW_DATE;
    filter.leaf[5].op = AIGEN_RAW_FILTER_LT;
    filter.leaf[5].constant = 9131;
    filter.leaf[6].column = 3;
    filter.leaf[6].type = AIGEN_RAW_DEC2;
    filter.leaf[6].op = AIGEN_RAW_FILTER_NE;
    filter.leaf[6].constant = 600;
    filter.leaf[7].column = 3;
    filter.leaf[7].type = AIGEN_RAW_DEC2;
    filter.leaf[7].op = AIGEN_RAW_FILTER_LE;
    filter.leaf[7].constant = 600;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set raw filter range pair");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 1 &&
               filtered_tile.rows == 1,
           "range pair keeps matching row");
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 0,
           "range pair reaches end");
  }
  aigen_raw_tile_close(filter_reader);
  filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, op_schema, 4, 4, 4,
                             &filter_reader, error, sizeof error),
         "open raw filter range guard reader");
  if (filter_reader != NULL) {
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.leaf_count = 2;
    filter.leaf[0].column = 0;
    filter.leaf[0].type = AIGEN_RAW_I64;
    filter.leaf[0].op = AIGEN_RAW_FILTER_GT;
    filter.leaf[0].constant = INT64_MAX;
    filter.leaf[1].column = 0;
    filter.leaf[1].type = AIGEN_RAW_I64;
    filter.leaf[1].op = AIGEN_RAW_FILTER_LE;
    filter.leaf[1].constant = 10;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set raw filter gt max range");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 0 &&
               aigen_raw_tile_input_rows(filter_reader) == 1,
           "gt max range falls back and rejects row");
  }
  aigen_raw_tile_close(filter_reader);
  filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, op_schema, 4, 4, 4,
                             &filter_reader, error, sizeof error),
         "open raw filter lt min reader");
  if (filter_reader != NULL) {
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.leaf_count = 2;
    filter.leaf[0].column = 0;
    filter.leaf[0].type = AIGEN_RAW_I64;
    filter.leaf[0].op = AIGEN_RAW_FILTER_LT;
    filter.leaf[0].constant = INT64_MIN;
    filter.leaf[1].column = 0;
    filter.leaf[1].type = AIGEN_RAW_I64;
    filter.leaf[1].op = AIGEN_RAW_FILTER_GE;
    filter.leaf[1].constant = 0;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set raw filter lt min range");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 0 &&
               aigen_raw_tile_input_rows(filter_reader) == 1,
           "lt min range falls back and rejects row");
  }
  aigen_raw_tile_close(filter_reader);
  filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, op_schema, 4, 4, 4,
                             &filter_reader, error, sizeof error),
         "open raw filter mixed type reader");
  if (filter_reader != NULL) {
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.leaf_count = 2;
    filter.leaf[0].column = 1;
    filter.leaf[0].type = AIGEN_RAW_I32;
    filter.leaf[0].op = AIGEN_RAW_FILTER_GE;
    filter.leaf[0].constant = 0;
    filter.leaf[1].column = 1;
    filter.leaf[1].type = AIGEN_RAW_I64;
    filter.leaf[1].op = AIGEN_RAW_FILTER_LE;
    filter.leaf[1].constant = 30;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set raw filter mixed type pair");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 1 &&
               filtered_tile.rows == 1,
           "mixed type pair falls back to general check");
  }
  aigen_raw_tile_close(filter_reader);
  filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, op_schema, 4, 4, 4,
                             &filter_reader, error, sizeof error),
         "open raw filter unknown type reader");
  if (filter_reader != NULL) {
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.leaf_count = 1;
    filter.leaf[0].column = 1;
    filter.leaf[0].type = AIGEN_RAW_STR;
    filter.leaf[0].op = AIGEN_RAW_FILTER_EQ;
    filter.leaf[0].constant = 0;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set raw filter unknown type leaf");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) == 1 &&
               filtered_tile.rows == 1,
           "unknown filter type passes conservative check");
  }
  aigen_raw_tile_close(filter_reader);
  expect(write_file(input_path, "30\tc\t7.50\n1\tbad\n"),
         "write raw filter error fixture");
  filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema7, 3, 3, 2, &filter_reader,
                             error, sizeof error),
         "open raw filter error reader");
  if (filter_reader != NULL) {
    aigen_raw_filter filter;
    memset(&filter, 0, sizeof(filter));
    filter.leaf_count = 1;
    filter.leaf[0].column = 0;
    filter.leaf[0].type = AIGEN_RAW_I32;
    filter.leaf[0].op = AIGEN_RAW_FILTER_GE;
    filter.leaf[0].constant = 20;
    expect(aigen_raw_tile_set_filter(filter_reader, &filter, error,
                                     sizeof error),
           "set raw filter error mask");
    aigen_raw_tile filtered_tile;
    expect(aigen_raw_tile_next(filter_reader, &filtered_tile, error,
                               sizeof error) < 0,
           "raw filtered scan validates later field counts");
    expect(strstr(error, "line 2") != NULL,
           "raw filtered error keeps global line");
  }
  aigen_raw_tile_close(filter_reader);

  expect(write_file(input_path,
                    "1\t1\t0.00\tx\n"
                    "12\t12\t0.01\ty\n"
                    "123\t123\t1.23\tz\n"
                    "1234\t1234\t12.34\tw\n"
                    "12345\t12345\t123.45\tv\n"
                    "123456\t123456\t1234.56\tu\n"
                    "1234567\t1234567\t12345.67\tt\n"
                    "12345678\t12345678\t123456.78\ts\n"
                    "00000042\t0000000000042\t000000.05\tlead\n"
                    "123456789\t123456789\t99999999.99\tlong\n"
                    "-7\t-7\t-1.23\tneg\n"
                    "2147483647\t9223372036854775807\t"
                    "-92233720368547758.08\tmax\n"),
         "write short digit fixture");
  static const aigen_raw_column schema9[] = {
      {"id", AIGEN_RAW_I32, 0},
      {"big", AIGEN_RAW_I64, 1},
      {"amount", AIGEN_RAW_DEC2, 2},
      {"name", AIGEN_RAW_STR, 3},
  };
  table = NULL;
  expect(aigen_raw_open(input_path, schema9, 4, 4, &table, error, sizeof error),
         "load short digit fixture");
  if (table != NULL && aigen_raw_rows(table) == 12) {
    const int32_t *ids = aigen_raw_i32(table, 0);
    const int64_t *big = aigen_raw_i64(table, 1);
    const int64_t *amounts = aigen_raw_dec2(table, 2);
    static const int32_t expected_ids[12] = {
        1,       12,      123,     1234,    12345,    123456,
        1234567, 12345678, 42,     123456789, -7,      2147483647};
    static const int64_t expected_big[12] = {
        1,       12,      123,     1234,    12345,    123456,
        1234567, 12345678, 42,     123456789, -7,      INT64_MAX};
    static const int64_t expected_amounts[12] = {
        0,         1,         123,       1234,      12345,
        123456,    1234567,   12345678,  5,         9999999999ll,
        -123,      INT64_MIN};
    int ok = ids != NULL && big != NULL && amounts != NULL;
    for (int row = 0; ok && row < 12; ++row)
      ok = ids[row] == expected_ids[row] &&
           big[row] == expected_big[row] &&
           amounts[row] == expected_amounts[row];
    expect(ok, "short digit open values");
  } else {
    expect(0, "short digit fixture shape");
  }
  aigen_raw_close(table);

  aigen_raw_tile_reader *short_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema9, 4, 4, 5, &short_reader,
                             error, sizeof error),
         "open short digit lazy reader");
  if (short_reader != NULL) {
    expect(aigen_raw_tile_set_lazy(short_reader, 0x7ull, error, sizeof error),
           "mark numeric short digit columns lazy");
    aigen_raw_tile short_tile;
    expect(aigen_raw_tile_next(short_reader, &short_tile, error, sizeof error) ==
               1,
           "short digit lazy tile one");
    expect(short_tile.rows == 5, "short digit lazy tile one rows");
    uint64_t picks[3] = {4, 0, 3};
    int32_t out_ids[5] = {0, 0, 0, 0, 0};
    int64_t out_big[5] = {0, 0, 0, 0, 0};
    int64_t out_amounts[5] = {0, 0, 0, 0, 0};
    expect(aigen_raw_tile_decode_selected(
               &short_tile, 0, AIGEN_RAW_I32, picks, 3, out_ids, 1, error,
               sizeof error),
           "decode lazy short i32");
    expect(out_ids[4] == 12345 && out_ids[0] == 1 && out_ids[3] == 1234,
           "lazy short i32 values");
    expect(aigen_raw_tile_decode_selected(
               &short_tile, 1, AIGEN_RAW_I64, picks, 3, out_big, 1, error,
               sizeof error),
           "decode lazy short i64");
    expect(out_big[4] == 12345 && out_big[0] == 1 && out_big[3] == 1234,
           "lazy short i64 values");
    expect(aigen_raw_tile_decode_selected(
               &short_tile, 2, AIGEN_RAW_DEC2, picks, 3, out_amounts, 1,
               error, sizeof error),
           "decode lazy short decimal");
    expect(out_amounts[4] == 12345 && out_amounts[0] == 0 &&
               out_amounts[3] == 1234,
           "lazy short decimal values");
    expect(aigen_raw_tile_next(short_reader, &short_tile, error, sizeof error) ==
               1,
           "short digit lazy tile two");
    uint64_t tail[2] = {0, 4};
    int32_t tail_ids[5] = {0, 0, 0, 0, 0};
    int64_t tail_amounts[5] = {0, 0, 0, 0, 0};
    expect(aigen_raw_tile_decode_selected(&short_tile, 0, AIGEN_RAW_I32, tail,
                                          2, tail_ids, 1, error,
                                          sizeof error) &&
               tail_ids[0] == 123456 && tail_ids[4] == 123456789,
           "lazy fallback i32 values");
    expect(aigen_raw_tile_decode_selected(&short_tile, 2, AIGEN_RAW_DEC2, tail,
                                          2, tail_amounts, 1, error,
                                          sizeof error) &&
               tail_amounts[0] == 123456 && tail_amounts[4] == 9999999999ll,
           "lazy fallback decimal values");
    expect(aigen_raw_tile_next(short_reader, &short_tile, error, sizeof error) ==
               1,
           "short digit lazy tile three");
    uint64_t edge[2] = {0, 1};
    int64_t edge_big[2] = {0, 0};
    int64_t edge_amounts[2] = {0, 0};
    expect(aigen_raw_tile_decode_selected(&short_tile, 1, AIGEN_RAW_I64, edge,
                                          2, edge_big, 1, error,
                                          sizeof error) &&
               edge_big[0] == -7 && edge_big[1] == INT64_MAX,
           "lazy fallback i64 values");
    expect(aigen_raw_tile_decode_selected(&short_tile, 2, AIGEN_RAW_DEC2, edge,
                                          2, edge_amounts, 1, error,
                                          sizeof error) &&
               edge_amounts[0] == -123 && edge_amounts[1] == INT64_MIN,
           "lazy extreme decimal values");
  }
  aigen_raw_tile_close(short_reader);

  expect(write_file(input_path, "12345678\t12345678\t123.45"),
         "write short digit eof fixture");
  static const aigen_raw_column schema10[] = {
      {"id", AIGEN_RAW_I32, 0},
      {"big", AIGEN_RAW_I64, 1},
      {"amount", AIGEN_RAW_DEC2, 2},
  };
  short_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema10, 3, 3, 1, &short_reader,
                             error, sizeof error),
         "open short digit eof reader");
  if (short_reader != NULL) {
    aigen_raw_tile eof_tile;
    expect(aigen_raw_tile_next(short_reader, &eof_tile, error, sizeof error) ==
               1,
           "short digit eof tile");
    const int32_t *eof_ids = eof_tile.data[0];
    const int64_t *eof_big = eof_tile.data[1];
    const int64_t *eof_amounts = eof_tile.data[2];
    expect(eof_ids != NULL && eof_ids[0] == 12345678 &&
               eof_big != NULL && eof_big[0] == 12345678 &&
               eof_amounts != NULL && eof_amounts[0] == 12345,
           "short digit eof fallback values");
  }
  aigen_raw_tile_close(short_reader);

  expect(write_file(input_path,
                    "0.00\n0.01\n1.23\n12.34\n123.45\n1234.56\n12345.67\n"
                    "00001.23\n99999.99\n"),
         "write decimal width fixture");
  static const aigen_raw_column decimal_width[] = {
      {"amount", AIGEN_RAW_DEC2, 0}};
  table = NULL;
  expect(aigen_raw_open(input_path, decimal_width, 1, 1, &table, error,
                        sizeof error),
         "load decimal width fixture");
  if (table != NULL && aigen_raw_rows(table) == 9) {
    const int64_t *amounts = aigen_raw_dec2(table, 0);
    static const int64_t expected[9] = {0,    1,    123,     1234, 12345,
                                        123456, 1234567, 123, 9999999};
    int ok = amounts != NULL;
    for (int row = 0; ok && row < 9; ++row)
      ok = amounts[row] == expected[row];
    expect(ok, "decimal width mask values");
  } else {
    expect(0, "decimal width fixture shape");
  }
  aigen_raw_close(table);

  expect(write_file(input_path,
                    "1994-01-01\t1.00\n"
                    "2100-12-31\t99999.99\n"
                    "1899-12-31\t0.04\n"
                    "2101-01-01\t17.00\n"
                    "0000-01-01\t0.00\n"
                    "9999-12-31\t0001.50\n"),
         "write date fast fixture");
  static const aigen_raw_column schema11[] = {
      {"day", AIGEN_RAW_DATE, 0},
      {"amount", AIGEN_RAW_DEC2, 1},
  };
  table = NULL;
  expect(aigen_raw_open(input_path, schema11, 2, 2, &table, error,
                        sizeof error),
         "load date fast fixture");
  if (table != NULL && aigen_raw_rows(table) == 6) {
    const int32_t *days = aigen_raw_date(table, 0);
    const int64_t *amounts = aigen_raw_dec2(table, 1);
    static const int32_t expected_days[6] = {8766, 47846, -25568, 47847,
                                             -719528, 2932896};
    static const int64_t expected_amounts[6] = {100, 9999999, 4, 1700, 0, 150};
    int ok = days != NULL && amounts != NULL;
    for (int row = 0; ok && row < 6; ++row)
      ok = days[row] == expected_days[row] &&
           amounts[row] == expected_amounts[row];
    expect(ok, "date fast values");
  } else {
    expect(0, "date fast fixture shape");
  }
  aigen_raw_close(table);

  aigen_raw_tile_reader *date_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema11, 2, 2, 3, &date_reader, error,
                             sizeof error),
         "open date fast tile reader");
  if (date_reader != NULL) {
    expect(aigen_raw_tile_set_lazy(date_reader, 0x1ull, error, sizeof error),
           "mark date lazy");
    aigen_raw_tile date_tile;
    expect(aigen_raw_tile_next(date_reader, &date_tile, error, sizeof error) ==
               1,
           "date lazy tile");
    uint64_t picks[2] = {1, 2};
    int32_t out_days[3] = {0, 0, 0};
    expect(aigen_raw_tile_decode_selected(&date_tile, 0, AIGEN_RAW_DATE, picks,
                                          2, out_days, 1, error,
                                          sizeof error) &&
               out_days[1] == 47846 && out_days[2] == -25568,
           "lazy date values");
    expect(aigen_raw_tile_next(date_reader, &date_tile, error, sizeof error) ==
               1,
           "date lazy tile second");
    int32_t tail_days[3] = {0, 0, 0};
    expect(aigen_raw_tile_decode_selected(&date_tile, 0, AIGEN_RAW_DATE, NULL,
                                          3, tail_days, 0, error,
                                          sizeof error) &&
               tail_days[0] == 47847 && tail_days[1] == -719528 &&
               tail_days[2] == 2932896,
           "lazy date slow years");
    expect(aigen_raw_tile_next(date_reader, &date_tile, error, sizeof error) ==
               0,
           "date lazy eof");
  }
  aigen_raw_tile_close(date_reader);

  aigen_raw_tile_reader *date_filter_reader = NULL;
  expect(aigen_raw_tile_open(input_path, schema11, 2, 2, 3, &date_filter_reader,
                             error, sizeof error),
         "open date filter reader");
  if (date_filter_reader != NULL) {
    aigen_raw_filter date_filter;
    memset(&date_filter, 0, sizeof(date_filter));
    date_filter.leaf_count = 1;
    date_filter.leaf[0].column = 0;
    date_filter.leaf[0].type = AIGEN_RAW_DATE;
    date_filter.leaf[0].op = AIGEN_RAW_FILTER_GE;
    date_filter.leaf[0].constant = 47847;
    expect(aigen_raw_tile_set_filter(date_filter_reader, &date_filter, error,
                                     sizeof error),
           "set date filter");
    int kept = 0;
    for (;;) {
      aigen_raw_tile filtered;
      int got = aigen_raw_tile_next(date_filter_reader, &filtered, error,
                                    sizeof error);
      expect(got >= 0, "date filter tile next");
      if (got <= 0)
        break;
      kept += (int)filtered.rows;
    }
    expect(kept == 2 && aigen_raw_tile_input_rows(date_filter_reader) == 6,
           "date filter keeps two rows");
  }
  aigen_raw_tile_close(date_filter_reader);

  static const aigen_raw_column date_only[] = {{"day", AIGEN_RAW_DATE, 0}};
  static const char *const bad_dates[] = {
      "1994-1-02",  "1994-01-2",  "1994-01-0a", "1994_01-02",
      "1994-01_02", "1994-13-01", "1994-00-12", "1994-01-00",
      "1994-01-32", "1994-01-02 "};
  for (size_t index = 0; index < sizeof(bad_dates) / sizeof(bad_dates[0]);
       ++index) {
    char line[32];
    snprintf(line, sizeof line, "%s\n", bad_dates[index]);
    expect(write_file(input_path, line), "write bad date");
    table = NULL;
    expect(!aigen_raw_open(input_path, date_only, 1, 1, &table, error,
                           sizeof error),
           "reject malformed date");
    if (table != NULL)
      aigen_raw_close(table);
  }
  static const aigen_raw_column dec_only[] = {{"amount", AIGEN_RAW_DEC2, 0}};
  static const char *const bad_decimals[] = {
      "12a.34", "12.3a", "1.2.3", "1,23", ".01", "12.3.45"};
  for (size_t index = 0;
       index < sizeof(bad_decimals) / sizeof(bad_decimals[0]); ++index) {
    char line[32];
    snprintf(line, sizeof line, "%s\n", bad_decimals[index]);
    expect(write_file(input_path, line), "write bad decimal");
    table = NULL;
    expect(!aigen_raw_open(input_path, dec_only, 1, 1, &table, error,
                           sizeof error),
           "reject malformed decimal");
    if (table != NULL)
      aigen_raw_close(table);
  }


  char parallel_path[128];
  snprintf(parallel_path, sizeof parallel_path, "/tmp/aigen_raw_parallel_file_%ld.tsv",
           (long)getpid());
  static const aigen_raw_column parallel_schema[] = {
      {"id", AIGEN_RAW_I32, 0},
      {"name", AIGEN_RAW_STR, 1},
      {"value", AIGEN_RAW_I32, 2},
  };
  const int parallel_rows = 60000;
  FILE *parallel_file = fopen(parallel_path, "wb");
  expect(parallel_file != NULL, "open parallel_file raw fixture");
  if (parallel_file != NULL) {
    for (int row = 0; row < parallel_rows; ++row) {
      if (row + 1 == parallel_rows)
        fprintf(parallel_file, "%d\tname_%d\t%d", row, row, row * 3);
      else
        fprintf(parallel_file, "%d\tname_%d\t%d\n", row, row, row * 3);
    }
    expect(fclose(parallel_file) == 0, "write parallel_file raw fixture");

  {
    static const aigen_raw_column layout7_schema[] = {
        {"d", AIGEN_RAW_DATE, 0},       {"s1", AIGEN_RAW_STR, 1},
        {"s2", AIGEN_RAW_STR, 2},       {"v1", AIGEN_RAW_DEC2, 3},
        {"v2", AIGEN_RAW_DEC2, 4},      {"v3", AIGEN_RAW_DEC2, 5},
        {"v4", AIGEN_RAW_DEC2, 6},
    };
    static const char *const layout7_rows[5] = {
        "1992-01-02\tA\tF\t1.00\t2.50\t0.05\t0.02\n",
        "1993-03-04\tN\tO\t10.25\t100.50\t0.01\t0.06\r\n",
        "1995-06-07\tR\tF\t50.00\t1234.56\t0.07\t0.08\n",
        "1996-08-09\tA\tO\t0.50\t999.99\t0.09\t0.10\n",
        "1998-12-01\tN\tF\t7.77\t88.88\t0.11\t0.12",
    };
    char layout_path[128];
    snprintf(layout_path, sizeof layout_path, "/tmp/aigen_raw_layout_%ld.tsv",
             (long)getpid());
    FILE *layout_file = fopen(layout_path, "wb");
    expect(layout_file != NULL, "open layout fixture");
    if (layout_file != NULL) {
      for (int row = 0; row < 5; ++row)
        fputs(layout7_rows[row], layout_file);
      expect(fclose(layout_file) == 0, "write layout fixture");
      aigen_raw_table *layout_table = NULL;
      expect(aigen_raw_open(layout_path, layout7_schema, 7, 7, &layout_table,
                            error, sizeof error) &&
                 layout_table != NULL && aigen_raw_rows(layout_table) == 5,
             "layout eager baseline");
      aigen_raw_tile_reader *layout_reader = NULL;
      expect(aigen_raw_tile_open(layout_path, layout7_schema, 7, 7, 2,
                                 &layout_reader, error, sizeof error) &&
                 layout_reader != NULL,
             "layout tile open");
      if (layout_table != NULL && layout_reader != NULL) {
        const int32_t *days = aigen_raw_date(layout_table, 0);
        int layout_ok = days != NULL;
        uint64_t seen = 0;
        for (;;) {
          aigen_raw_tile tile;
          int got =
              aigen_raw_tile_next(layout_reader, &tile, error, sizeof error);
          expect(got >= 0, "layout tile next");
          if (got <= 0)
            break;
          expect(tile.rows == 1 || tile.rows == 2, "layout tile rows");
          const int32_t *td = tile.data[0];
          const int64_t *t1 = tile.data[3];
          const int64_t *t2 = tile.data[4];
          const int64_t *t3 = tile.data[5];
          const int64_t *t4 = tile.data[6];
          for (uint64_t row = 0; row < tile.rows && layout_ok; ++row) {
            uint64_t physical = seen + row;
            const aigen_raw_slice *s1 = tile.data[1];
            const aigen_raw_slice *s2 = tile.data[2];
            size_t len1 = 0, len2 = 0;
            const char *text1 =
                aigen_raw_text(layout_table, 1, physical, &len1);
            const char *text2 =
                aigen_raw_text(layout_table, 2, physical, &len2);
            layout_ok =
                td[row] == days[physical] &&
                t1[row] == aigen_raw_dec2(layout_table, 3)[physical] &&
                t2[row] == aigen_raw_dec2(layout_table, 4)[physical] &&
                t3[row] == aigen_raw_dec2(layout_table, 5)[physical] &&
                t4[row] == aigen_raw_dec2(layout_table, 6)[physical] &&
                s1[row].length == len1 &&
                memcmp(tile.base + s1[row].offset, text1, len1) == 0 &&
                s2[row].length == len2 &&
                memcmp(tile.base + s2[row].offset, text2, len2) == 0;
          }
          seen += tile.rows;
        }
        expect(layout_ok && seen == 5, "layout tile matches eager");
      }
      if (layout_reader != NULL)
        aigen_raw_tile_close(layout_reader);
      if (layout_table != NULL)
        aigen_raw_close(layout_table);

      layout_file = fopen(layout_path, "wb");
      expect(layout_file != NULL, "rewrite layout error fixture");
      if (layout_file != NULL) {
        fputs("1992-01-02\tA\tF\t1.00\t2.50\t0.05\t0.02\n", layout_file);
        fputs("1993-13-04\tN\tO\t10.25\t100.50\t0.01\t0.06\n", layout_file);
        expect(fclose(layout_file) == 0, "write layout error fixture");
        layout_reader = NULL;
        if (aigen_raw_tile_open(layout_path, layout7_schema, 7, 7, 2,
                                &layout_reader, error, sizeof error)) {
          aigen_raw_tile tile;
          int got = aigen_raw_tile_next(layout_reader, &tile, error,
                                        sizeof error);
          expect(got < 0 && strstr(error, "line 2") != NULL &&
                     strstr(error, "date") != NULL,
                 "layout specialized date error");
          aigen_raw_tile_close(layout_reader);
        }
      }
    }
    unlink(layout_path);
  }

  {
    static const aigen_raw_column layout4_schema[] = {
        {"a", AIGEN_RAW_I32, 0},
        {"b", AIGEN_RAW_I32, 1},
        {"c", AIGEN_RAW_DATE, 2},
        {"d", AIGEN_RAW_DATE, 3},
    };
    static const char *const layout4_rows[4] = {
        "1\t-2\t1992-01-02\t1992-02-03\n",
        "25\t100\t1995-06-07\t1996-07-08\r\n",
        "0\t2147\t1998-12-01\t1998-12-02\n",
        "42\t7\t1999-01-01\t1999-01-02",
    };
    char layout_path[128];
    snprintf(layout_path, sizeof layout_path, "/tmp/aigen_raw_numdate_%ld.tsv",
             (long)getpid());
    FILE *layout_file = fopen(layout_path, "wb");
    expect(layout_file != NULL, "open numdate fixture");
    if (layout_file != NULL) {
      for (int row = 0; row < 4; ++row)
        fputs(layout4_rows[row], layout_file);
      expect(fclose(layout_file) == 0, "write numdate fixture");
      aigen_raw_table *layout_table = NULL;
      expect(aigen_raw_open(layout_path, layout4_schema, 4, 4, &layout_table,
                            error, sizeof error) &&
                 layout_table != NULL && aigen_raw_rows(layout_table) == 4,
             "numdate eager baseline");
      aigen_raw_tile_reader *layout_reader = NULL;
      expect(aigen_raw_tile_open(layout_path, layout4_schema, 4, 4, 1,
                                 &layout_reader, error, sizeof error) &&
                 layout_reader != NULL,
             "numdate tile open");
      if (layout_table != NULL && layout_reader != NULL) {
        const int32_t *a = aigen_raw_i32(layout_table, 0);
        const int32_t *b = aigen_raw_i32(layout_table, 1);
        const int32_t *c = aigen_raw_date(layout_table, 2);
        const int32_t *d = aigen_raw_date(layout_table, 3);
        int layout_ok = a != NULL && b != NULL && c != NULL && d != NULL;
        uint64_t seen = 0;
        for (;;) {
          aigen_raw_tile tile;
          int got =
              aigen_raw_tile_next(layout_reader, &tile, error, sizeof error);
          expect(got >= 0, "numdate tile next");
          if (got <= 0)
            break;
          const int32_t *ta = tile.data[0];
          const int32_t *tb = tile.data[1];
          const int32_t *tc = tile.data[2];
          const int32_t *td = tile.data[3];
          for (uint64_t row = 0; row < tile.rows && layout_ok; ++row) {
            uint64_t physical = seen + row;
            layout_ok = ta[row] == a[physical] && tb[row] == b[physical] &&
                        tc[row] == c[physical] && td[row] == d[physical];
          }
          seen += tile.rows;
        }
        expect(layout_ok && seen == 4, "numdate tile matches eager");
      }
      if (layout_reader != NULL)
        aigen_raw_tile_close(layout_reader);
      if (layout_table != NULL)
        aigen_raw_close(layout_table);
      layout_file = fopen(layout_path, "wb");
      expect(layout_file != NULL, "rewrite numdate error fixture");
      if (layout_file != NULL) {
        fputs("1\t2\t1992-01-02\t1992-02-03\n", layout_file);
        fputs("3\tbad\t1992-01-02\t1992-02-03\n", layout_file);
        expect(fclose(layout_file) == 0, "write numdate error fixture");
        layout_reader = NULL;
        if (aigen_raw_tile_open(layout_path, layout4_schema, 4, 4, 1,
                                &layout_reader, error, sizeof error)) {
          aigen_raw_tile tile;
          int got = aigen_raw_tile_next(layout_reader, &tile, error,
                                        sizeof error);
          expect(got == 1, "numdate first tile ok");
          got = aigen_raw_tile_next(layout_reader, &tile, error,
                                    sizeof error);
          expect(got < 0 && strstr(error, "line 2") != NULL &&
                     strstr(error, "i32") != NULL,
                 "numdate specialized i32 error");
          aigen_raw_tile_close(layout_reader);
        }
      }
    }
    unlink(layout_path);
  }


  {
    static const aigen_raw_column eager2_schema[] = {
        {"a", AIGEN_RAW_I32, 0},
        {"b", AIGEN_RAW_I32, 1},
    };
    char eager_path[128];
    snprintf(eager_path, sizeof eager_path, "/tmp/aigen_raw_eager2_%ld.tsv",
             (long)getpid());
    FILE *eager_file = fopen(eager_path, "wb");
    expect(eager_file != NULL, "open eager2 fixture");
    if (eager_file != NULL) {
      fputs("1\t-2\n25\t100\r\n0\t2147", eager_file);
      expect(fclose(eager_file) == 0, "write eager2 fixture");
      aigen_raw_table *eager_table = NULL;
      expect(aigen_raw_open(eager_path, eager2_schema, 2, 2, &eager_table,
                            error, sizeof error) &&
                 eager_table != NULL && aigen_raw_rows(eager_table) == 3 &&
                 aigen_raw_i32(eager_table, 0) != NULL &&
                 aigen_raw_i32(eager_table, 0)[1] == 25 &&
                 aigen_raw_i32(eager_table, 1)[1] == 100 &&
                 aigen_raw_i32(eager_table, 1)[2] == 2147,
             "eager2 layout values and CRLF/EOF");
      if (eager_table != NULL)
        aigen_raw_close(eager_table);
      eager_file = fopen(eager_path, "wb");
      if (eager_file != NULL) {
        fputs("1\tbad\n", eager_file);
        expect(fclose(eager_file) == 0, "write eager2 error fixture");
        eager_table = NULL;
        error[0] = 0;
        expect(!aigen_raw_open(eager_path, eager2_schema, 2, 2, &eager_table,
                               error, sizeof error) &&
                   eager_table == NULL && strstr(error, "line 1") != NULL &&
                   strstr(error, "b") != NULL,
               "eager2 layout parse error");
      }
    }
    unlink(eager_path);
  }

  {
    static const aigen_raw_column eager3_schema[] = {
        {"id", AIGEN_RAW_I32, 1},
        {"name", AIGEN_RAW_STR, 2},
    };
    char eager_path[128];
    snprintf(eager_path, sizeof eager_path, "/tmp/aigen_raw_eager3_%ld.tsv",
             (long)getpid());
    FILE *eager_file = fopen(eager_path, "wb");
    expect(eager_file != NULL, "open eager3 fixture");
    if (eager_file != NULL) {
      fputs("skip\t123\tfoo\r\nother\t-5\tbar\nlast\t42\tbaz", eager_file);
      expect(fclose(eager_file) == 0, "write eager3 fixture");
      aigen_raw_table *eager_table = NULL;
      expect(aigen_raw_open(eager_path, eager3_schema, 2, 3, &eager_table,
                            error, sizeof error) &&
                 eager_table != NULL && aigen_raw_rows(eager_table) == 3 &&
                 aigen_raw_i32(eager_table, 0)[0] == 123 &&
                 aigen_raw_i32(eager_table, 0)[1] == -5 &&
                 aigen_raw_i32(eager_table, 0)[2] == 42,
             "eager3 skip layout values and CRLF/EOF");
      if (eager_table != NULL) {
        size_t len = 0;
        const char *text = aigen_raw_text(eager_table, 1, 0, &len);
        expect(text != NULL && len == 3 && memcmp(text, "foo", 3) == 0,
               "eager3 skip layout text");
        aigen_raw_close(eager_table);
      }
      eager_file = fopen(eager_path, "wb");
      if (eager_file != NULL) {
        fputs("s\t1\tok\ns\tbad\tno\n", eager_file);
        expect(fclose(eager_file) == 0, "write eager3 error fixture");
        eager_table = NULL;
        error[0] = 0;
        expect(!aigen_raw_open(eager_path, eager3_schema, 2, 3, &eager_table,
                               error, sizeof error) &&
                   eager_table == NULL && strstr(error, "line 2") != NULL &&
                   strstr(error, "id") != NULL,
               "eager3 skip layout parse error");
      }
    }
    unlink(eager_path);
  }


  {
    static const aigen_raw_column compact4_schema[] = {
        {"id", AIGEN_RAW_I32, 0},
        {"name", AIGEN_RAW_STR, 1},
        {"tag", AIGEN_RAW_STR, 2},
        {"cnt", AIGEN_RAW_I32, 3},
    };
    char compact_path[128];
    snprintf(compact_path, sizeof compact_path,
             "/tmp/aigen_raw_compactmix4_%ld.tsv", (long)getpid());
    FILE *compact_file = fopen(compact_path, "wb");
    expect(compact_file != NULL, "open compactmix4 fixture");
    if (compact_file != NULL) {
      fputs("1\tfoo\tx\t10\n2\tbar\ty\t20\r\n3\tbaz\tz\t30", compact_file);
      expect(fclose(compact_file) == 0, "write compactmix4 fixture");
      aigen_raw_tile_reader *reader = NULL;
      expect(aigen_raw_tile_open(compact_path, compact4_schema, 4, 4, 2,
                                 &reader, error, sizeof error) &&
                 reader != NULL,
             "open compactmix4 reader");
      if (reader != NULL) {
        expect(aigen_raw_tile_set_lazy_compact(reader, 1ull, error,
                                               sizeof error),
               "set compactmix4 lazy");
        uint64_t seen = 0;
        int ok = 1;
        for (;;) {
          aigen_raw_tile tile;
          int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
          expect(got >= 0, "compactmix4 next");
          if (got <= 0)
            break;
          expect(tile.compact_lazy == 1 && tile.field_count == 4 &&
                     tile.row_offsets != NULL,
                 "compactmix4 tile metadata");
          int32_t ids[2] = {0, 0};
          expect(aigen_raw_tile_decode_selected(
                     &tile, 0, AIGEN_RAW_I32, NULL, tile.rows, ids, 0, error,
                     sizeof error),
                 "compactmix4 decode lazy id");
          const aigen_raw_slice *names = tile.data[1];
          const aigen_raw_slice *tags = tile.data[2];
          const int32_t *counts = tile.data[3];
          for (uint64_t r = 0; r < tile.rows && ok; ++r) {
            if (ids[r] != (int32_t)(seen + r + 1) ||
                counts[r] != (int32_t)((seen + r + 1) * 10) ||
                names[r].length != 3 || tags[r].length != 1)
              ok = 0;
          }
          seen += tile.rows;
        }
        expect(ok && seen == 3, "compactmix4 values");
        aigen_raw_tile_close(reader);
      }
    }
    unlink(compact_path);
  }

  {
    static const aigen_raw_column compact2_schema[] = {
        {"id", AIGEN_RAW_I32, 0},
        {"d", AIGEN_RAW_DATE, 1},
    };
    char compact_path[128];
    snprintf(compact_path, sizeof compact_path,
             "/tmp/aigen_raw_compactmix2_%ld.tsv", (long)getpid());
    FILE *compact_file = fopen(compact_path, "wb");
    expect(compact_file != NULL, "open compactmix2 fixture");
    if (compact_file != NULL) {
      fputs("10\t1992-01-02\n20\t1993-03-04\r\n30\t1994-05-06",
            compact_file);
      expect(fclose(compact_file) == 0, "write compactmix2 fixture");
      aigen_raw_tile_reader *reader = NULL;
      expect(aigen_raw_tile_open(compact_path, compact2_schema, 2, 2, 1,
                                 &reader, error, sizeof error) &&
                 reader != NULL,
             "open compactmix2 reader");
      if (reader != NULL) {
        expect(aigen_raw_tile_set_lazy_compact(reader, 1ull, error,
                                               sizeof error),
               "set compactmix2 lazy");
        uint64_t seen = 0;
        int ok = 1;
        for (;;) {
          aigen_raw_tile tile;
          int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
          expect(got >= 0, "compactmix2 next");
          if (got <= 0)
            break;
          expect(tile.compact_lazy == 1 && tile.field_count == 2 &&
                     tile.row_offsets != NULL,
                 "compactmix2 tile metadata");
          int32_t ids[1] = {0};
          expect(aigen_raw_tile_decode_selected(
                     &tile, 0, AIGEN_RAW_I32, NULL, tile.rows, ids, 0, error,
                     sizeof error),
                 "compactmix2 decode lazy id");
          const int32_t *dates = tile.data[1];
          if (ids[0] != (int32_t)((seen + 1) * 10) || dates[0] <= 0)
            ok = 0;
          seen += tile.rows;
        }
        expect(ok && seen == 3, "compactmix2 values");
        aigen_raw_tile_close(reader);
      }
    }
    unlink(compact_path);
  }

  {
    static const aigen_raw_column filter4_schema[] = {
        {"d", AIGEN_RAW_DATE, 0},
        {"a", AIGEN_RAW_DEC2, 1},
        {"b", AIGEN_RAW_DEC2, 2},
        {"c", AIGEN_RAW_DEC2, 3},
    };
    char filter_path[128];
    snprintf(filter_path, sizeof filter_path,
             "/tmp/aigen_raw_filterdate_%ld.tsv", (long)getpid());
    char long_row[512];
    int long_used = snprintf(long_row, sizeof long_row, "1994-06-15\t");
    for (int index = 0; index < 40; ++index)
      long_row[long_used++] = '0';
    snprintf(long_row + long_used, sizeof long_row - long_used,
             "1.00\tx\t6.00\n");
    char fixture[2048];
    int used = snprintf(fixture, sizeof fixture, "%s%s%s%s%s%s%s%s",
                        "1994-01-01\t17.00\t1.00\t5.00\r\n",
                        "1993-12-31\t17.00\tx\t5.00\n",
                        "1995-01-01\t17.00\tx\t5.00\n",
                        "1994-06-15\t24.00\tx\t5.00\n",
                        "1994-06-15\t17.00\tx\t4.99\n",
                        "1994-06-15\t0000000000000001.00\tx\t6.00\n",
                        "1994-06-15\tbad\tx\t6.00\n",
                        "1994-6-15\t17.00\tx\t6.00\n");
    used += snprintf(fixture + used, sizeof fixture - (size_t)used,
                     "%s%s%s%s",
                     "1994-13-01\t17.00\tx\t6.00\n", long_row,
                     "1994-12-31\t17.00\tx\t7.00", "");
    expect(used > 0 && (size_t)used < sizeof fixture &&
               write_file(filter_path, fixture),
           "write filtered date layout fixture");
    static const char *const kept_rows[7][4] = {
        {"1994-01-01", "17.00", "1.00", "5.00"},
        {"1994-06-15", "0000000000000001.00", "x", "6.00"},
        {"1994-06-15", "bad", "x", "6.00"},
        {"1994-6-15", "17.00", "x", "6.00"},
        {"1994-13-01", "17.00", "x", "6.00"},
        {"1994-06-15", NULL, "x", "6.00"},
        {"1994-12-31", "17.00", "x", "7.00"},
    };
    aigen_raw_tile_reader *reader = NULL;
    expect(aigen_raw_tile_open(filter_path, filter4_schema, 4, 4, 2, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open filtered date layout reader");
    if (reader != NULL) {
      aigen_raw_filter filter;
      fill_date_filter4(&filter);
      expect(aigen_raw_tile_set_filter(reader, &filter, error, sizeof error),
             "set filtered date layout filter");
      uint64_t seen = 0;
      int match = 1;
      for (;;) {
        aigen_raw_tile tile;
        int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
        expect(got >= 0, "filtered date layout next");
        if (got <= 0)
          break;
        for (uint64_t row = 0; row < tile.rows && match; ++row, ++seen) {
          if (seen >= 7)
            match = 0;
          for (uint32_t column = 0; column < 4 && match; ++column) {
            const char *expected = kept_rows[seen][column];
            if (expected == NULL) {
              const aigen_raw_slice *slices = tile.data[column];
              if (slices[row].length <= 21)
                match = 0;
            } else if (!slice_matches(&tile, column, row, expected)) {
              match = 0;
            }
          }
        }
      }
      expect(match && seen == 7 &&
                 aigen_raw_tile_input_rows(reader) == 11,
             "filtered date layout keeps exact rows");
      aigen_raw_tile_close(reader);
    }

    reader = NULL;
    expect(aigen_raw_tile_open(filter_path, filter4_schema, 4, 4, 1, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open filtered date layout midstream reader");
    if (reader != NULL) {
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 1,
             "filtered date layout first unfiltered tile");
      aigen_raw_filter filter;
      fill_date_filter4(&filter);
      expect(aigen_raw_tile_set_filter(reader, &filter, error, sizeof error),
             "set filtered date layout midstream filter");
      uint64_t kept = 0;
      for (;;) {
        int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
        expect(got >= 0, "filtered date layout midstream next");
        if (got <= 0)
          break;
        kept += tile.rows;
      }
      expect(kept == 6 && aigen_raw_tile_input_rows(reader) == 11,
             "filtered date layout midstream exact rows");
      aigen_raw_tile_close(reader);
    }

    expect(write_file(filter_path,
                      "1994-01-01\t17.00\tx\t6.00\n"
                      "1994-01-01\t17.00\n"),
           "write filtered date layout field count error");
    reader = NULL;
    if (aigen_raw_tile_open(filter_path, filter4_schema, 4, 4, 1, &reader,
                            error, sizeof error) &&
        reader != NULL) {
      aigen_raw_filter filter;
      fill_date_filter4(&filter);
      expect(aigen_raw_tile_set_filter(reader, &filter, error, sizeof error),
             "set filtered date layout short row filter");
      aigen_raw_tile tile;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == 1 && tile.rows == 1, "filtered date layout first valid");
      got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got < 0 && strstr(error, "line 2") != NULL &&
                 strstr(error, "field count") != NULL,
             "filtered date layout short row error");
      aigen_raw_tile_close(reader);
    }

    expect(write_file(filter_path,
                      "1994-01-01\t17.00\tx\t6.00\n"
                      "1994-01-01\t17.00\tx\t6.00\textra\n"),
           "write filtered date layout extra field error");
    reader = NULL;
    if (aigen_raw_tile_open(filter_path, filter4_schema, 4, 4, 2, &reader,
                            error, sizeof error) &&
        reader != NULL) {
      aigen_raw_filter filter;
      fill_date_filter4(&filter);
      expect(aigen_raw_tile_set_filter(reader, &filter, error, sizeof error),
             "set filtered date layout extra field filter");
      aigen_raw_tile tile;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got < 0 && strstr(error, "line 2") != NULL,
             "filtered date layout extra field error");
      aigen_raw_tile_close(reader);
    }

    expect(write_file(filter_path, "1994-01-01\t17.00"),
           "write filtered date layout partial error");
    reader = NULL;
    if (aigen_raw_tile_open(filter_path, filter4_schema, 4, 4, 2, &reader,
                            error, sizeof error) &&
        reader != NULL) {
      aigen_raw_filter filter;
      fill_date_filter4(&filter);
      expect(aigen_raw_tile_set_filter(reader, &filter, error, sizeof error),
             "set filtered date layout partial filter");
      aigen_raw_tile tile;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got < 0 && strstr(error, "line 1") != NULL,
             "filtered date layout partial row error");
      aigen_raw_tile_close(reader);
    }

    expect(write_file(filter_path, "1993-01-01\t17.00\tx\t6.00"),
           "write filtered date layout rejected eof");
    reader = NULL;
    if (aigen_raw_tile_open(filter_path, filter4_schema, 4, 4, 2, &reader,
                            error, sizeof error) &&
        reader != NULL) {
      aigen_raw_filter filter;
      fill_date_filter4(&filter);
      expect(aigen_raw_tile_set_filter(reader, &filter, error, sizeof error),
             "set filtered date layout rejected eof filter");
      aigen_raw_tile tile;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == 0 && aigen_raw_tile_input_rows(reader) == 1,
             "filtered date layout rejected eof returns empty");
      aigen_raw_tile_close(reader);
    }

    static const aigen_raw_column skip4_schema[] = {
        {"d", AIGEN_RAW_DATE, 0},
        {"a", AIGEN_RAW_DEC2, 1},
        {"b", AIGEN_RAW_DEC2, 3},
    };
    expect(write_file(filter_path,
                      "1994-01-01\t17.00\tx\t6.00\n"
                      "1993-01-01\t17.00\tx\t6.00\n"),
           "write filtered date layout skip fixture");
    reader = NULL;
    if (aigen_raw_tile_open(filter_path, skip4_schema, 3, 4, 2, &reader, error,
                            sizeof error) &&
        reader != NULL) {
      aigen_raw_filter filter;
      memset(&filter, 0, sizeof filter);
      filter.leaf_count = 2;
      filter.leaf[0].column = 0;
      filter.leaf[0].type = AIGEN_RAW_DATE;
      filter.leaf[0].op = AIGEN_RAW_FILTER_GE;
      filter.leaf[0].constant = 8766;
      filter.leaf[1].column = 0;
      filter.leaf[1].type = AIGEN_RAW_DATE;
      filter.leaf[1].op = AIGEN_RAW_FILTER_LT;
      filter.leaf[1].constant = 9131;
      expect(aigen_raw_tile_set_filter(reader, &filter, error, sizeof error),
             "set filtered date layout skip filter");
      aigen_raw_tile tile;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == 1 && tile.rows == 1, "filtered skip layout fallback");
      aigen_raw_tile_close(reader);
    }

    static const aigen_raw_column wrong4_schema[] = {
        {"d", AIGEN_RAW_DATE, 0},
        {"a", AIGEN_RAW_DEC2, 1},
        {"b", AIGEN_RAW_DEC2, 2},
        {"c", AIGEN_RAW_I32, 3},
    };
    reader = NULL;
    if (aigen_raw_tile_open(filter_path, wrong4_schema, 4, 4, 2, &reader, error,
                            sizeof error) &&
        reader != NULL) {
      aigen_raw_filter filter;
      memset(&filter, 0, sizeof filter);
      filter.leaf_count = 2;
      filter.leaf[0].column = 0;
      filter.leaf[0].type = AIGEN_RAW_DATE;
      filter.leaf[0].op = AIGEN_RAW_FILTER_GE;
      filter.leaf[0].constant = 8766;
      filter.leaf[1].column = 0;
      filter.leaf[1].type = AIGEN_RAW_DATE;
      filter.leaf[1].op = AIGEN_RAW_FILTER_LT;
      filter.leaf[1].constant = 9131;
      expect(aigen_raw_tile_set_filter(reader, &filter, error, sizeof error),
             "set filtered date layout wrong type filter");
      aigen_raw_tile tile;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == 1 && tile.rows == 1, "filtered wrong type fallback");
      aigen_raw_tile_close(reader);
    }

    expect(write_file(filter_path,
                      "1994-01-01\t17.00\tx\t6.00\n"
                      "1994-01-01\t17.00\tx\t6.00\n"
                      "1993-01-01\t17.00\tx\t6.00\n"),
           "write filtered date layout unsupported check fixture");
    reader = NULL;
    if (aigen_raw_tile_open(filter_path, filter4_schema, 4, 4, 2, &reader,
                            error, sizeof error) &&
        reader != NULL) {
      aigen_raw_filter filter;
      memset(&filter, 0, sizeof filter);
      filter.leaf_count = 3;
      filter.leaf[0].column = 1;
      filter.leaf[0].type = AIGEN_RAW_DEC2;
      filter.leaf[0].op = AIGEN_RAW_FILTER_GE;
      filter.leaf[0].constant = 0;
      filter.leaf[1].column = 1;
      filter.leaf[1].type = AIGEN_RAW_DEC2;
      filter.leaf[1].op = AIGEN_RAW_FILTER_LE;
      filter.leaf[1].constant = 2000;
      filter.leaf[2].column = 1;
      filter.leaf[2].type = AIGEN_RAW_DEC2;
      filter.leaf[2].op = AIGEN_RAW_FILTER_LT;
      filter.leaf[2].constant = 2400;
      expect(aigen_raw_tile_set_filter(reader, &filter, error, sizeof error),
             "set filtered date layout unsupported check filter");
      aigen_raw_tile tile;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == 1 && tile.rows == 2,
             "filtered unsupported check fallback");
      aigen_raw_tile_close(reader);
    }

    reader = NULL;
    if (aigen_raw_tile_open(filter_path, filter4_schema, 4, 4, 4, &reader,
                            error, sizeof error) &&
        reader != NULL) {
      aigen_raw_filter filter;
      memset(&filter, 0, sizeof filter);
      filter.leaf_count = 1;
      filter.leaf[0].column = 1;
      filter.leaf[0].type = AIGEN_RAW_I32;
      filter.leaf[0].op = AIGEN_RAW_FILTER_GE;
      filter.leaf[0].constant = 0;
      expect(aigen_raw_tile_set_filter(reader, &filter, error, sizeof error),
             "set filtered date layout type mismatch filter");
      aigen_raw_tile tile;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == 1 && tile.rows == 3,
             "filtered type mismatch passes conservative check");
      aigen_raw_tile_close(reader);
    }
    unlink(filter_path);
  }

  expect(setenv("AIGEN_RAW_THREADS", "4", 1) == 0,
           "enable opt-in parallel threads");
    aigen_raw_table *parallel_table = NULL;
    error[0] = 0;
    expect(aigen_raw_open(parallel_path, parallel_schema, 3, 3, &parallel_table,
                          error, sizeof error),
           "parallel raw open parallel_file fixture");
    expect(parallel_table != NULL && aigen_raw_rows(parallel_table) ==
                                       (uint64_t)parallel_rows,
           "parallel raw rows match");
    if (parallel_table != NULL &&
        aigen_raw_rows(parallel_table) == (uint64_t)parallel_rows) {
      const int32_t *ids = aigen_raw_i32(parallel_table, 0);
      const int32_t *values = aigen_raw_i32(parallel_table, 2);
      int parallel_ok = ids != NULL && values != NULL;
      for (int row = 0; row < parallel_rows && parallel_ok; ++row)
        parallel_ok = ids[row] == row && values[row] == row * 3;
      if (parallel_ok) {
        size_t name_length = 0;
        const char *last_name =
            aigen_raw_text(parallel_table, 1, (uint64_t)parallel_rows - 1,
                           &name_length);
        char expected_name[32];
        int expected_len =
            snprintf(expected_name, sizeof expected_name, "name_%d",
                     parallel_rows - 1);
        parallel_ok = last_name != NULL && name_length == (size_t)expected_len &&
                   memcmp(last_name, expected_name, name_length) == 0;
      }
      expect(parallel_ok, "parallel raw values and final no-newline row");
    }
    if (parallel_table != NULL)
      aigen_raw_close(parallel_table);

    expect(setenv("AIGEN_RAW_THREADS", "99", 1) == 0,
           "set invalid opt-in threads value");
    parallel_table = NULL;
    error[0] = 0;
    expect(aigen_raw_open(parallel_path, parallel_schema, 3, 3,
                          &parallel_table, error, sizeof error) &&
               parallel_table != NULL &&
               aigen_raw_rows(parallel_table) == (uint64_t)parallel_rows,
           "invalid thread value falls back to serial");
    if (parallel_table != NULL)
      aigen_raw_close(parallel_table);
    expect(setenv("AIGEN_RAW_THREADS", "4", 1) == 0,
           "restore opt-in parallel threads");

    parallel_file = fopen(parallel_path, "wb");
    expect(parallel_file != NULL, "rewrite parallel_file raw fixture");
    if (parallel_file != NULL) {
      for (int row = 0; row < parallel_rows; ++row) {
        if (row == 30000)
          fprintf(parallel_file, "%d\tname_%d\tbad\n", row, row);
        else
          fprintf(parallel_file, "%d\tname_%d\t%d\n", row, row, row * 3);
      }
      expect(fclose(parallel_file) == 0, "write parallel_file raw error fixture");
      parallel_table = NULL;
      error[0] = 0;
      expect(!aigen_raw_open(parallel_path, parallel_schema, 3, 3, &parallel_table,
                             error, sizeof error) &&
                 parallel_table == NULL &&
                 strstr(error, "line 30001") != NULL &&
                 strstr(error, "value") != NULL,
             "parallel raw error carries global line and column");
    }
  }
  unsetenv("AIGEN_RAW_THREADS");
  unlink(parallel_path);

  {
    static const aigen_raw_column compact_last_schema[] = {
        {"c0", AIGEN_RAW_STR, 0},
        {"c1", AIGEN_RAW_STR, 1},
        {"c2", AIGEN_RAW_STR, 2},
        {"day", AIGEN_RAW_DATE, 3},
    };
    expect(write_file(input_path,
                      "1\t2\t3\t1995-12-31\r\n"
                      "22\tlong-long-long-long-long-long-long-long\t333\t1996-01-01\n"
                      "444\tx\ty\t1996-02-02\n"
                      "5\tz\tw\t1996-03-05\n"),
           "write compact last edge fixture");
    aigen_raw_tile_reader *reader = NULL;
    expect(aigen_raw_tile_open(input_path, compact_last_schema, 4, 4, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact last edge reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 0x7ull, error,
                                             sizeof error),
             "set compact last edge lazy columns");
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 2,
             "compact last edge first tile");
      const int32_t *days = (const int32_t *)tile.data[3];
      expect(days != NULL && days[0] == 9495 && days[1] == 9496 &&
                 tile.row_offsets != NULL && tile.row_offsets[0] == 0 &&
                 tile.row_offsets[1] > 0,
             "compact last edge first tile values");
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 2,
             "compact last edge second tile");
      days = (const int32_t *)tile.data[3];
      expect(days != NULL && days[0] == 9528,
             "compact last edge second tile values");
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 0,
             "compact last edge exact tile reaches eof");
    }
    aigen_raw_tile_close(reader);

    static const char *const compact_last_bad[] = {
        "1\t2\t3\tbadbadbad0\n",
        "1\t2\t3\tbad\n",
        "1\t2\t3\tbadbadbad0",
        "1\t2\n",
        "x\ty",
    };
    static const char *const compact_last_bad_msg[] = {
        "date", "date", "date", "wrong field count", "wrong field count",
    };
    for (size_t index = 0; index < 5; ++index) {
      expect(write_file(input_path, compact_last_bad[index]),
             "write compact last bad fixture");
      reader = NULL;
      expect(aigen_raw_tile_open(input_path, compact_last_schema, 4, 4, 4,
                                 &reader, error, sizeof error) &&
                 reader != NULL,
             "open compact last bad reader");
      if (reader != NULL) {
        expect(aigen_raw_tile_set_lazy_compact(reader, 0x7ull, error,
                                               sizeof error),
               "set compact last bad lazy columns");
        aigen_raw_tile tile;
        error[0] = 0;
        int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
        expect(got == -1 && strstr(error, compact_last_bad_msg[index]) != NULL,
               "compact last rejects malformed row");
      }
      aigen_raw_tile_close(reader);
    }
  }

  {
    static const aigen_raw_column numdate_schema[] = {
        {"a", AIGEN_RAW_I32, 0},
        {"b", AIGEN_RAW_I32, 1},
        {"c", AIGEN_RAW_DATE, 2},
        {"d", AIGEN_RAW_DATE, 3},
    };
    static const char *const numdate_bad[] = {
        "1\t2\t1992/01/02\t1992-02-03\n",
        "1\t2\t1992-0a-02\t1992-02-03\n",
        "1\t2\t1992-13-02\t1992-02-03\n",
        "1\t2\t1992-01-02\t1992-0a-03\n",
        "1\t2\t1992-01-02\t1992-02-03\tx\n",
        "1\t2\t1992-13-02\t1992-02-03\tx\n",
        "1\t2\t1992-0a-02\t1992-02-03",
        "1\t1\n",
        "1\t2\t1992-01-02\n",
        "1x\t2\t1992-01-02\t1992-02-03\n",
    };
    static const char *const numdate_bad_msg[] = {
        "date", "date", "date", "date", "wrong field count",
        "date", "date", "wrong field count", "wrong field count", "i32",
    };
    for (size_t index = 0; index < 10; ++index) {
      expect(write_file(input_path, numdate_bad[index]),
             "write numdate edge bad fixture");
      aigen_raw_tile_reader *reader = NULL;
      expect(aigen_raw_tile_open(input_path, numdate_schema, 4, 4, 4, &reader,
                                 error, sizeof error) &&
                 reader != NULL,
             "open numdate edge bad reader");
      if (reader != NULL) {
        aigen_raw_tile tile;
        error[0] = 0;
        int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
        expect(got == -1 &&
                   strstr(error, numdate_bad_msg[index]) != NULL,
               "numdate rejects malformed row");
      }
      aigen_raw_tile_close(reader);
    }
    static const struct {
      const char *text;
      int mode;
    } numdate_good[] = {
        {"1\t2\t0001-01-02\t9999-02-03\n", 0},
        {"123456789\t1\t1992-01-02\t1992-02-03\n", 1},
        {"1\t123456789\t1992-01-02\t1992-02-03\n", 2},
        {"1\t2\t1992-01-02\r\t1992-02-03\n", 3},
    };
    for (size_t index = 0; index < 4; ++index) {
      expect(write_file(input_path, numdate_good[index].text),
             "write numdate edge good fixture");
      aigen_raw_tile_reader *reader = NULL;
      expect(aigen_raw_tile_open(input_path, numdate_schema, 4, 4, 4, &reader,
                                 error, sizeof error) &&
                 reader != NULL,
             "open numdate edge good reader");
      if (reader != NULL) {
        aigen_raw_tile tile;
        int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
        expect(got == 1 && tile.rows == 1,
               "numdate edge good parses row");
        if (got == 1 && tile.rows == 1) {
          const int32_t *a = (const int32_t *)tile.data[0];
          const int32_t *b = (const int32_t *)tile.data[1];
          const int32_t *c = (const int32_t *)tile.data[2];
          const int32_t *d = (const int32_t *)tile.data[3];
          if (numdate_good[index].mode == 0)
            expect(c != NULL && d != NULL && c[0] < 0 && d[0] > 0,
                   "numdate edge wide years");
          else if (numdate_good[index].mode == 1)
            expect(a != NULL && b != NULL && a[0] == 123456789 && b[0] == 1,
                   "numdate edge first field slow fallback");
          else if (numdate_good[index].mode == 2)
            expect(a != NULL && b != NULL && a[0] == 1 &&
                       b[0] == 123456789,
                   "numdate edge second field slow fallback");
          else
            expect(c != NULL && d != NULL && c[0] > 0 && d[0] > c[0],
                   "numdate edge strips cr before tab");
        }
      }
      aigen_raw_tile_close(reader);
    }
  }

  {
    static const aigen_raw_column dec_pair_schema[] = {
        {"day", AIGEN_RAW_DATE, 0}, {"s1", AIGEN_RAW_STR, 1},
        {"s2", AIGEN_RAW_STR, 2},   {"v1", AIGEN_RAW_DEC2, 3},
        {"v2", AIGEN_RAW_DEC2, 4},  {"v3", AIGEN_RAW_DEC2, 5},
        {"v4", AIGEN_RAW_DEC2, 6},
    };
    expect(write_file(input_path,
                      "1992-01-02\tA\tF\t1.2\t2.00\t3.00\t4.00\n"
                      "1992-01-03\tA\tF\t1.00\t1.2\t3.00\t4.00\n"
                      "1992-01-04\tA\tF\t1.00\t2.00\t1.2\t4.00\n"
                      "1992-01-05\tA\tF\t1.00\t2.00\t3.00\t1.2\n"
                      "1992-01-06\tA\tF\t+1.00\t+2.00\t3.00\t4.00\n"
                      "1992-01-07\tA\tF\t1.00\t2.00\t+3.00\t+4.00\n"
                      "1992-01-08\tA\tF\t1.00\t2.00\t3.00\t4.00\n"),
           "write decimal pair edge fixture");
    aigen_raw_tile_reader *reader = NULL;
    expect(aigen_raw_tile_open(input_path, dec_pair_schema, 7, 7, 2, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open decimal pair edge reader");
    if (reader != NULL) {
      static const int64_t expected[7][4] = {
          {120, 200, 300, 400},
          {100, 120, 300, 400},
          {100, 200, 120, 400},
          {100, 200, 300, 120},
          {100, 200, 300, 400},
          {100, 200, 300, 400},
          {100, 200, 300, 400},
      };
      uint64_t seen = 0;
      int values_ok = 1;
      for (;;) {
        aigen_raw_tile tile;
        int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
        expect(got >= 0, "decimal pair edge next");
        if (got <= 0)
          break;
        for (uint64_t row = 0; row < tile.rows; ++row) {
          uint64_t physical = seen + row;
          if (physical >= 7)
            values_ok = 0;
          else
            for (uint32_t column = 0; column < 4; ++column) {
              const int64_t *values =
                  (const int64_t *)tile.data[3 + column];
              if (values == NULL ||
                  values[row] != expected[physical][column])
                values_ok = 0;
            }
        }
        seen += tile.rows;
      }
      expect(values_ok && seen == 7, "decimal pair edge fallback values");
    }
    aigen_raw_tile_close(reader);

    static const char *const dec_pair_bad[] = {
        "1992-01-02\tA\tF\t1a.00\t2.00\t3.00\t4.00\n",
        "1992-01-02\tA\tF\t1.00\t2a.00\t3.00\t4.00\n",
        "1992-01-02\tA\tF\t1.00\t2.00\t1a.00\t4.00\n",
        "1992-01-02\tA\tF\t1.00\t2.00\t3.00\t4a.00\n",
        "1992-01-02\tA\tF\t1a.00\t1.2\t3.00\t4.00\n",
        "1992-01-02\tA\tF\t1.00\t2.00\t1a.00\t1.2\n",
        "1992-01-02\tA\tF\t1.00\t2.00\t1a.00\t4.00",
    };
    for (size_t index = 0; index < 7; ++index) {
      char dec_pair_text[256];
      if (index + 1 == 7)
        snprintf(dec_pair_text, sizeof dec_pair_text, "%s",
                 dec_pair_bad[index]);
      else
        snprintf(dec_pair_text, sizeof dec_pair_text,
                 "%s1992-01-02\tA\tF\t1.00\t2.00\t3.00\t4.00\n",
                 dec_pair_bad[index]);
      expect(write_file(input_path, dec_pair_text),
             "write decimal pair bad fixture");
      reader = NULL;
      expect(aigen_raw_tile_open(input_path, dec_pair_schema, 7, 7, 4,
                                 &reader, error, sizeof error) &&
                 reader != NULL,
             "open decimal pair bad reader");
      if (reader != NULL) {
        aigen_raw_tile tile;
        error[0] = 0;
        int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
        expect(got == -1 && strstr(error, "numeric") != NULL,
               "decimal pair rejects malformed value");
      }
      aigen_raw_tile_close(reader);
    }
  }

  {
    static const aigen_raw_column eager_schema[] = {
        {"a", AIGEN_RAW_I32, 0},
        {"b", AIGEN_RAW_I32, 1},
    };
    expect(write_file(input_path, "12\t3456789"),
           "write eager tail fixture");
    aigen_raw_table *table = NULL;
    expect(aigen_raw_open(input_path, eager_schema, 2, 2, &table, error,
                          sizeof error) &&
               table != NULL && aigen_raw_rows(table) == 1 &&
               aigen_raw_i32(table, 0) != NULL &&
               aigen_raw_i32(table, 0)[0] == 12 &&
               aigen_raw_i32(table, 1) != NULL &&
               aigen_raw_i32(table, 1)[0] == 3456789,
           "eager tail pending row parses");
    if (table != NULL)
      aigen_raw_close(table);
    expect(write_file(input_path, "1x\t3456789"),
           "write eager tail error fixture");
    table = NULL;
    error[0] = 0;
    expect(!aigen_raw_open(input_path, eager_schema, 2, 2, &table, error,
                           sizeof error) &&
               table == NULL && strstr(error, "line 1") != NULL &&
               strstr(error, "i32") != NULL,
           "eager tail pending invalid rejects");
  }

  {
    static const aigen_raw_column dec_shape_schema[] = {
        {"day", AIGEN_RAW_DATE, 0}, {"s1", AIGEN_RAW_STR, 1},
        {"s2", AIGEN_RAW_STR, 2},   {"v1", AIGEN_RAW_DEC2, 3},
        {"v2", AIGEN_RAW_DEC2, 4},  {"v3", AIGEN_RAW_DEC2, 5},
        {"v4", AIGEN_RAW_DEC2, 6},
    };
    expect(write_file(input_path,
                      "1992-01-03\tA\tF\t1.00\t1234.56\t0.04\t0.02\n"
                      "1992-01-04\tA\tF\t1.00\t12345.67\t0.04\t0.02\n"
                      "1992-01-05\tA\tF\t12.34\t12345.67\t0.04\t0.02\n"
                      "1992-01-06\tA\tF\t12.34\t123456.78\t0.04\t0.02"),
           "write fast decimal shape fixture");
    aigen_raw_tile_reader *reader = NULL;
    expect(aigen_raw_tile_open(input_path, dec_shape_schema, 7, 7, 3, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open fast decimal shape reader");
    if (reader != NULL) {
      static const int32_t expected_dates[4] = {8037, 8038, 8039, 8040};
      static const int64_t expected_values[4][4] = {
          {100, 123456, 4, 2},
          {100, 1234567, 4, 2},
          {1234, 1234567, 4, 2},
          {1234, 12345678, 4, 2},
      };
      uint64_t seen = 0;
      int values_ok = 1;
      for (;;) {
        aigen_raw_tile tile;
        int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
        expect(got >= 0, "fast decimal shape next");
        if (got <= 0)
          break;
        for (uint64_t row = 0; row < tile.rows; ++row) {
          uint64_t physical = seen + row;
          if (physical >= 4)
            values_ok = 0;
          else {
            const int32_t *dates = (const int32_t *)tile.data[0];
            if (dates == NULL || dates[row] != expected_dates[physical])
              values_ok = 0;
            for (uint32_t column = 0; column < 4; ++column) {
              const int64_t *values =
                  (const int64_t *)tile.data[3 + column];
              if (values == NULL ||
                  values[row] != expected_values[physical][column])
                values_ok = 0;
            }
          }
        }
        seen += tile.rows;
      }
      expect(values_ok && seen == 4, "fast decimal shape values");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path,
                      "1992-01-07\tA\tF\t1.00\t12345.67\t0.04\t0.02\r\n"
                      "1992-01-08\tA\tF\t1.0\t2.00\t3.00\t4.00\n"),
           "write fast decimal fallback fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, dec_shape_schema, 7, 7, 2, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open fast decimal fallback reader");
    if (reader != NULL) {
      static const int64_t expected_fallback[2][4] = {
          {100, 1234567, 4, 2},
          {100, 200, 300, 400},
      };
      uint32_t rows_seen = 0;
      int values_ok = 1;
      for (;;) {
        aigen_raw_tile tile;
        int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
        expect(got >= 0, "fast decimal fallback next");
        if (got <= 0)
          break;
        for (uint64_t row = 0; row < tile.rows; ++row) {
          uint64_t physical = rows_seen + row;
          if (physical >= 2)
            values_ok = 0;
          else
            for (uint32_t column = 0; column < 4; ++column) {
              const int64_t *values =
                  (const int64_t *)tile.data[3 + column];
              if (values == NULL ||
                  values[row] != expected_fallback[physical][column])
                values_ok = 0;
            }
        }
        rows_seen += (uint32_t)tile.rows;
      }
      expect(values_ok && rows_seen == 2, "fast decimal fallback values");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path,
                      "1992-01-09\tA\tF\t12.3a\t12345.67\t0.04\t0.02\n"),
           "write fast decimal malformed fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, dec_shape_schema, 7, 7, 2, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open fast decimal malformed reader");
    if (reader != NULL) {
      aigen_raw_tile tile;
      error[0] = 0;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == -1 && strstr(error, "numeric") != NULL &&
                 strstr(error, "v1") != NULL,
             "fast decimal malformed rejects");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path,
                      "1992-01-09\tA\tF\t12.34\t12345.67\t0.04\n"),
           "write fast decimal field count fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, dec_shape_schema, 7, 7, 2, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open fast decimal field count reader");
    if (reader != NULL) {
      aigen_raw_tile tile;
      error[0] = 0;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == -1 && strstr(error, "wrong field count") != NULL &&
                 strstr(error, "line 1") != NULL,
             "fast decimal field count rejects");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path,
                      "1992-13-01\tA\tF\t12.34\t12345.67\t0.04\t0.02\n"),
           "write fast decimal bad date fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, dec_shape_schema, 7, 7, 2, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open fast decimal bad date reader");
    if (reader != NULL) {
      aigen_raw_tile tile;
      error[0] = 0;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == -1 && strstr(error, "date") != NULL &&
                 strstr(error, "day") != NULL,
             "fast decimal bad date rejects");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path,
                      "1992-01-0a\tA\tF\t12.34\t12345.67\t0.04\t0.02\n"),
           "write fast decimal non-digit date fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, dec_shape_schema, 7, 7, 2, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open fast decimal non-digit date reader");
    if (reader != NULL) {
      aigen_raw_tile tile;
      error[0] = 0;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == -1 && strstr(error, "date") != NULL &&
                 strstr(error, "day") != NULL,
             "fast decimal non-digit date rejects");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path,
                      "1992-01-03\tA\tF\t12.34\t12345.67\t0.04\t0.0a\n"),
           "write fast decimal bad tax fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, dec_shape_schema, 7, 7, 2, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open fast decimal bad tax reader");
    if (reader != NULL) {
      aigen_raw_tile tile;
      error[0] = 0;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == -1 && strstr(error, "numeric") != NULL &&
                 strstr(error, "v4") != NULL,
             "fast decimal bad tax rejects");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path,
                      "1992-01-03\tABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
                      "abcdefghijklmnopqrstuvwxyz\tF\t1.00\t1234.56\t0.04"
                      "\t0.02\n"),
           "write fast decimal long row fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, dec_shape_schema, 7, 7, 2, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open fast decimal long row reader");
    if (reader != NULL) {
      aigen_raw_tile tile;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == 1 && tile.rows == 1,
             "fast decimal long row fallback tile");
      if (got == 1 && tile.rows == 1) {
        const int32_t *dates = (const int32_t *)tile.data[0];
        const aigen_raw_slice *first = (const aigen_raw_slice *)tile.data[1];
        const int64_t *values = (const int64_t *)tile.data[3];
        expect(dates != NULL && dates[0] == 8037 && first != NULL &&
                   first->length == 62 &&
                   memcmp(tile.base + first->offset,
                          "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789"
                          "abcdefghijklmnopqrstuvwxyz",
                          62) == 0 &&
                   values != NULL && values[0] == 100,
               "fast decimal long row fallback values");
      }
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path,
                      "1992-01-03\tA\tF\t12.34\t12345.67\t0.04\t0.02\tX\n"),
           "write fast decimal extra field fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, dec_shape_schema, 7, 7, 2, &reader,
                               error, sizeof error) &&
               reader != NULL,
           "open fast decimal extra field reader");
    if (reader != NULL) {
      aigen_raw_tile tile;
      error[0] = 0;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == -1 && strstr(error, "wrong field count") != NULL,
             "fast decimal extra field rejects");
    }
    aigen_raw_tile_close(reader);
  }

  {
    static const aigen_raw_column decode_pair_schema[] = {
        {"sk", AIGEN_RAW_I32, 0},    {"ok", AIGEN_RAW_I32, 1},
        {"price", AIGEN_RAW_DEC2, 2}, {"disc", AIGEN_RAW_DEC2, 3},
        {"day", AIGEN_RAW_DATE, 4},
    };
    expect(write_file(input_path,
                      "1\t10\t12.34\t0.04\t1992-01-02\n"
                      "12345\t2\t+12.34\t0.04\t1992-01-03\n"
                      "3\t30\t12.34\t-0.04\t1992-01-04\n"
                      "4\t40\t5.00\t0.04\t1992-01-05\n"
                      "-5\t-6\t+12.34\t-0.04\t1992-01-06\n"),
           "write compact decode pair fixture");
    aigen_raw_tile_reader *reader = NULL;
    expect(aigen_raw_tile_open(input_path, decode_pair_schema, 5, 5, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact decode pair reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 0xFull, error,
                                             sizeof error),
             "set compact decode pair lazy mask");
      aigen_raw_decode_target targets[4];
      uint32_t target_count = 0;
      for (uint32_t column = 0; column < 4; ++column) {
        targets[target_count].column = column;
        targets[target_count].type =
            column < 2 ? AIGEN_RAW_I32 : AIGEN_RAW_DEC2;
        targets[target_count].target = NULL;
        target_count++;
      }
      static const int64_t expected[5][4] = {
          {1, 10, 1234, 4},
          {12345, 2, 1234, 4},
          {3, 30, 1234, -4},
          {4, 40, 500, 4},
          {-5, -6, 1234, -4},
      };
      uint64_t picks[2] = {1, 0};
      uint64_t seen = 0;
      int values_ok = 1;
      for (;;) {
        aigen_raw_tile tile;
        int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
        expect(got >= 0, "compact decode pair next");
        if (got <= 0)
          break;
        int32_t sparse_i32[2][2] = {{0}};
        int64_t sparse_dec[2][2] = {{0}};
        for (uint32_t t = 0; t < 4; ++t)
          targets[t].target = t < 2 ? (void *)sparse_i32[t]
                                    : (void *)sparse_dec[t - 2];
        if (tile.rows == 2) {
          expect(aigen_raw_tile_decode_selected_multi(
                     &tile, picks, 2, targets, 4, 1, error, sizeof error),
                 "compact decode pair sparse decode");
          for (uint64_t row = 0; row < 2; ++row) {
            uint64_t physical = seen + row;
            if (physical >= 5)
              values_ok = 0;
            else {
              if (sparse_i32[0][row] != (int32_t)expected[physical][0] ||
                  sparse_i32[1][row] != (int32_t)expected[physical][1] ||
                  sparse_dec[0][row] != expected[physical][2] ||
                  sparse_dec[1][row] != expected[physical][3])
                values_ok = 0;
            }
          }
        }
        int32_t dense_i32[2][2] = {{0}};
        int64_t dense_dec[2][2] = {{0}};
        for (uint32_t t = 0; t < 4; ++t)
          targets[t].target = t < 2 ? (void *)dense_i32[t]
                                    : (void *)dense_dec[t - 2];
        expect(aigen_raw_tile_decode_selected_multi(
                   &tile, NULL, tile.rows, targets, 4, 0, error,
                   sizeof error),
               "compact decode pair dense decode");
        uint64_t bad_pick[1] = {99};
        int32_t bad_i0[1] = {0}, bad_i1[1] = {0};
        int64_t bad_d0[1] = {0}, bad_d1[1] = {0};
        aigen_raw_decode_target bad_targets[4];
        bad_targets[0] =
            (aigen_raw_decode_target){0, AIGEN_RAW_I32, bad_i0};
        bad_targets[1] =
            (aigen_raw_decode_target){1, AIGEN_RAW_I32, bad_i1};
        bad_targets[2] =
            (aigen_raw_decode_target){2, AIGEN_RAW_DEC2, bad_d0};
        bad_targets[3] =
            (aigen_raw_decode_target){3, AIGEN_RAW_DEC2, bad_d1};
        error[0] = 0;
        expect(!aigen_raw_tile_decode_selected_multi(
                   &tile, bad_pick, 1, bad_targets, 4, 1, error,
                   sizeof error) &&
                   strstr(error, "out of range") != NULL,
               "compact decode pair rejects out of range row");
        for (uint64_t row = 0; row < tile.rows; ++row) {
          uint64_t physical = seen + row;
          if (physical >= 5)
            values_ok = 0;
          else {
            if (dense_i32[0][row] != (int32_t)expected[physical][0] ||
                dense_i32[1][row] != (int32_t)expected[physical][1] ||
                dense_dec[0][row] != expected[physical][2] ||
                dense_dec[1][row] != expected[physical][3])
              values_ok = 0;
          }
        }
        seen += tile.rows;
      }
      expect(values_ok && seen == 5, "compact decode pair values");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path,
                      "1\t10\t1a.00\t0.04\t1992-01-02\n"),
           "write compact decode pair bad fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, decode_pair_schema, 5, 5, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact decode pair bad reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 0xFull, error,
                                             sizeof error),
             "set compact decode pair bad lazy mask");
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1,
             "compact decode pair bad tile");
      aigen_raw_decode_target targets[4];
      for (uint32_t column = 0; column < 4; ++column) {
        targets[column].column = column;
        targets[column].type =
            column < 2 ? AIGEN_RAW_I32 : AIGEN_RAW_DEC2;
        targets[column].target = NULL;
      }
      int32_t i0[1] = {0}, i1[1] = {0};
      int64_t d0[1] = {0}, d1[1] = {0};
      targets[0].target = i0;
      targets[1].target = i1;
      targets[2].target = d0;
      targets[3].target = d1;
      error[0] = 0;
      expect(!aigen_raw_tile_decode_selected_multi(
                 &tile, NULL, 1, targets, 4, 0, error, sizeof error) &&
                 strstr(error, "numeric") != NULL,
             "compact decode pair rejects malformed value");
    }
    aigen_raw_tile_close(reader);
  }

  {
    static const aigen_raw_column decode_four_schema[] = {
        {"a", AIGEN_RAW_I32, 0},
        {"b", AIGEN_RAW_I32, 1},
        {"c", AIGEN_RAW_DEC2, 2},
        {"d", AIGEN_RAW_DEC2, 3},
    };
    expect(write_file(input_path,
                      "1\t2\t3.00\t4.00\r\n"
                      "5\t6\t+3.00\t4.00\r\n"),
           "write compact decode four fixture");
    aigen_raw_tile_reader *reader = NULL;
    expect(aigen_raw_tile_open(input_path, decode_four_schema, 4, 4, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact decode four reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 0xFull, error,
                                             sizeof error),
             "set compact decode four lazy mask");
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 2,
             "compact decode four tile");
      aigen_raw_decode_target targets[4];
      int32_t a[2] = {0, 0}, b[2] = {0, 0};
      int64_t c[2] = {0, 0}, d[2] = {0, 0};
      targets[0] = (aigen_raw_decode_target){0, AIGEN_RAW_I32, a};
      targets[1] = (aigen_raw_decode_target){1, AIGEN_RAW_I32, b};
      targets[2] = (aigen_raw_decode_target){2, AIGEN_RAW_DEC2, c};
      targets[3] = (aigen_raw_decode_target){3, AIGEN_RAW_DEC2, d};
      expect(aigen_raw_tile_decode_selected_multi(
                 &tile, NULL, 2, targets, 4, 0, error, sizeof error) &&
                 a[0] == 1 && b[0] == 2 && c[0] == 300 && d[0] == 400 &&
                 a[1] == 5 && b[1] == 6 && c[1] == 300 && d[1] == 400,
             "compact decode four values strip cr");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path, "1\t2\t3.00\t4.00"),
           "write compact decode four near eof");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, decode_four_schema, 4, 4, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact decode four near eof reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 0xFull, error,
                                             sizeof error),
             "set compact decode four near eof lazy mask");
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 1,
             "compact decode four near eof tile");
      aigen_raw_decode_target targets[4];
      int32_t a[1] = {0}, b[1] = {0};
      int64_t c[1] = {0}, d[1] = {0};
      targets[0] = (aigen_raw_decode_target){0, AIGEN_RAW_I32, a};
      targets[1] = (aigen_raw_decode_target){1, AIGEN_RAW_I32, b};
      targets[2] = (aigen_raw_decode_target){2, AIGEN_RAW_DEC2, c};
      targets[3] = (aigen_raw_decode_target){3, AIGEN_RAW_DEC2, d};
      expect(aigen_raw_tile_decode_selected_multi(
                 &tile, NULL, 1, targets, 4, 0, error, sizeof error) &&
                 a[0] == 1 && b[0] == 2 && c[0] == 300 && d[0] == 400,
             "compact decode four near eof values");
    }
    aigen_raw_tile_close(reader);
  }

  {
    static const aigen_raw_column decode_skip_schema[] = {
        {"pk", AIGEN_RAW_I32, 0},
        {"sk", AIGEN_RAW_I32, 1},
        {"day", AIGEN_RAW_DATE, 2},
        {"qty", AIGEN_RAW_DEC2, 3},
    };
    expect(write_file(input_path,
                      "1\t2\t1992-01-02\t3.00\r\n"
                      "12345\t6\t1992-01-03\t+4.00\r\n"),
           "write compact decode skip fixture");
    aigen_raw_tile_reader *reader = NULL;
    expect(aigen_raw_tile_open(input_path, decode_skip_schema, 4, 4, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact decode skip reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 0xBull, error,
                                             sizeof error),
             "set compact decode skip lazy mask");
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 2,
             "compact decode skip tile");
      aigen_raw_decode_target targets[3];
      int32_t pk[2] = {0, 0}, sk[2] = {0, 0};
      int64_t qty[2] = {0, 0};
      targets[0] = (aigen_raw_decode_target){0, AIGEN_RAW_I32, pk};
      targets[1] = (aigen_raw_decode_target){1, AIGEN_RAW_I32, sk};
      targets[2] = (aigen_raw_decode_target){3, AIGEN_RAW_DEC2, qty};
      expect(aigen_raw_tile_decode_selected_multi(
                 &tile, NULL, 2, targets, 3, 0, error, sizeof error) &&
                 pk[0] == 1 && sk[0] == 2 && qty[0] == 300 && pk[1] == 12345 &&
                 sk[1] == 6 && qty[1] == 400,
             "compact decode skip values");
      uint64_t bad_pick[1] = {99};
      int32_t bad_pk[1] = {0}, bad_sk[1] = {0};
      int64_t bad_qty[1] = {0};
      aigen_raw_decode_target bad_targets[3];
      bad_targets[0] = (aigen_raw_decode_target){0, AIGEN_RAW_I32, bad_pk};
      bad_targets[1] = (aigen_raw_decode_target){1, AIGEN_RAW_I32, bad_sk};
      bad_targets[2] =
          (aigen_raw_decode_target){3, AIGEN_RAW_DEC2, bad_qty};
      error[0] = 0;
      expect(!aigen_raw_tile_decode_selected_multi(
                 &tile, bad_pick, 1, bad_targets, 3, 1, error,
                 sizeof error) &&
                 strstr(error, "out of range") != NULL,
             "compact decode skip rejects out of range row");
    }
    aigen_raw_tile_close(reader);
  }

  {
    static const aigen_raw_column lazy_pair_schema[] = {
        {"sk", AIGEN_RAW_I32, 0},
        {"ok", AIGEN_RAW_I32, 1},
        {"price", AIGEN_RAW_DEC2, 2},
        {"disc", AIGEN_RAW_DEC2, 3},
        {"day", AIGEN_RAW_DATE, 4},
    };
    expect(write_file(input_path,
                      "1\t10\t12.34\t0.04\t1992-01-02\n"
                      "2\t20\t5.00\t0.04\t1992-01-03\n"
                      "3\t30\t+12.34\t-0.04\t1992-01-04\n"),
           "write compact decode prefetch pair fixture");
    aigen_raw_tile_reader *reader = NULL;
    expect(aigen_raw_tile_open(input_path, lazy_pair_schema, 5, 5, 3,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact decode prefetch pair reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 0xFull, error,
                                             sizeof error),
             "set compact decode prefetch pair lazy mask");
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 3,
             "compact decode prefetch pair tile");
      int32_t sk[3] = {0}, ok[3] = {0};
      int64_t price[3] = {0}, disc[3] = {0};
      aigen_raw_decode_target targets[4];
      targets[0] = (aigen_raw_decode_target){0, AIGEN_RAW_I32, sk};
      targets[1] = (aigen_raw_decode_target){1, AIGEN_RAW_I32, ok};
      targets[2] = (aigen_raw_decode_target){2, AIGEN_RAW_DEC2, price};
      targets[3] = (aigen_raw_decode_target){3, AIGEN_RAW_DEC2, disc};
      expect(aigen_raw_tile_decode_selected_multi(
                 &tile, NULL, 3, targets, 4, 0, error, sizeof error) &&
                 sk[0] == 1 && ok[0] == 10 && price[0] == 1234 &&
                 disc[0] == 4 && sk[1] == 2 && ok[1] == 20 &&
                 price[1] == 500 && disc[1] == 4 && sk[2] == 3 &&
                 ok[2] == 30 && price[2] == 1234 && disc[2] == -4,
             "compact decode prefetch pair values");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path,
                      "12345678\t87654321\t12345.67\t1234.56\t1992-01-02\n"),
           "write compact decode pair long row");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, lazy_pair_schema, 5, 5, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact decode pair long row reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 0xFull, error,
                                             sizeof error),
             "set compact decode pair long row lazy mask");
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 1,
             "compact decode pair long row tile");
      int32_t sk[1] = {0}, ok[1] = {0};
      int64_t price[1] = {0}, disc[1] = {0};
      aigen_raw_decode_target targets[4];
      targets[0] = (aigen_raw_decode_target){0, AIGEN_RAW_I32, sk};
      targets[1] = (aigen_raw_decode_target){1, AIGEN_RAW_I32, ok};
      targets[2] = (aigen_raw_decode_target){2, AIGEN_RAW_DEC2, price};
      targets[3] = (aigen_raw_decode_target){3, AIGEN_RAW_DEC2, disc};
      expect(aigen_raw_tile_decode_selected_multi(
                 &tile, NULL, 1, targets, 4, 0, error, sizeof error) &&
                 sk[0] == 12345678 && ok[0] == 87654321 &&
                 price[0] == 1234567 && disc[0] == 123456,
             "compact decode pair long row values");
    }
    aigen_raw_tile_close(reader);

    static const aigen_raw_column lazy_skip_schema[] = {
        {"pk", AIGEN_RAW_I32, 0},
        {"sk", AIGEN_RAW_I32, 1},
        {"day", AIGEN_RAW_DATE, 2},
        {"qty", AIGEN_RAW_DEC2, 3},
    };
    expect(write_file(input_path,
                      "1\t2\t1992-01-02\t3.00\n"
                      "22\t3\t1992-01-03\t4.00\n"
                      "333\t4\t1992-01-04\t5.00\n"),
           "write compact decode skip prefetch fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, lazy_skip_schema, 4, 4, 3,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact decode skip prefetch reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 0xBull, error,
                                             sizeof error),
             "set compact decode skip prefetch lazy mask");
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 3,
             "compact decode skip prefetch tile");
      int32_t pk[3] = {0}, sk[3] = {0};
      int64_t qty[3] = {0};
      aigen_raw_decode_target targets[3];
      targets[0] = (aigen_raw_decode_target){0, AIGEN_RAW_I32, pk};
      targets[1] = (aigen_raw_decode_target){1, AIGEN_RAW_I32, sk};
      targets[2] = (aigen_raw_decode_target){3, AIGEN_RAW_DEC2, qty};
      expect(aigen_raw_tile_decode_selected_multi(
                 &tile, NULL, 3, targets, 3, 0, error, sizeof error) &&
                 pk[0] == 1 && sk[0] == 2 && qty[0] == 300 && pk[1] == 22 &&
                 sk[1] == 3 && qty[1] == 400 && pk[2] == 333 &&
                 sk[2] == 4 && qty[2] == 500,
             "compact decode skip prefetch values");
    }
    aigen_raw_tile_close(reader);
  }

  {
    static const aigen_raw_column skip_date_str_schema[] = {
        {"id", AIGEN_RAW_I32, 0},
        {"day", AIGEN_RAW_DATE, 1},
        {"prio", AIGEN_RAW_STR, 2},
    };
    expect(write_file(input_path,
                      "1\t1992-01-02\t1-URGENT\n"
                      "22\t1992-01-03\t5-LOW\r\n"
                      "333\t1992-01-04\t2-HIGH\n"
                      "4444\t1992-01-05\t3-MED\r\n"),
           "write compact skip date str fixture");
    aigen_raw_tile_reader *reader = NULL;
    expect(aigen_raw_tile_open(input_path, skip_date_str_schema, 3, 3, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact skip date str reader");
    if (reader != NULL) {
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 2 && tile.compact_lazy == 0,
             "compact skip date str eager tile");
      expect(aigen_raw_tile_set_lazy_compact(reader, 1u, error,
                                             sizeof error),
             "set compact skip date str lazy mask");
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 2 && tile.compact_lazy == 1 &&
                 tile.row_offsets != NULL,
             "compact skip date str lazy tile");
      const int32_t *dates = (const int32_t *)tile.data[1];
      const aigen_raw_slice *strides =
          (const aigen_raw_slice *)tile.data[2];
      expect(dates != NULL && dates[0] == 8038 && dates[1] == 8039,
             "compact skip date str dates");
      expect(strides != NULL && strides[0].length == 6 &&
                 memcmp(tile.base + strides[0].offset, "2-HIGH", 6) == 0 &&
                 strides[1].length == 5 &&
                 memcmp(tile.base + strides[1].offset, "3-MED", 5) == 0,
             "compact skip date str slices strip cr");
      aigen_raw_decode_target target = {0, AIGEN_RAW_I32, NULL};
      int32_t ids[2] = {0, 0};
      target.target = ids;
      expect(aigen_raw_tile_decode_selected_multi(
                 &tile, NULL, 2, &target, 1, 0, error, sizeof error) &&
                 ids[0] == 333 && ids[1] == 4444,
             "compact skip date str lazy decode");
      aigen_raw_tile eof_tile;
      expect(aigen_raw_tile_next(reader, &eof_tile, error, sizeof error) == 0,
             "compact skip date str eof");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path, "7\t1992-01-06\tOK"),
           "write compact skip date str tail fixture");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, skip_date_str_schema, 3, 3, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact skip date str tail reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 1u, error,
                                             sizeof error),
             "set compact skip date str tail lazy");
      aigen_raw_tile tile;
      expect(aigen_raw_tile_next(reader, &tile, error, sizeof error) == 1 &&
                 tile.rows == 1,
             "compact skip date str tail parses");
      const int32_t *dates = (const int32_t *)tile.data[1];
      const aigen_raw_slice *strides =
          (const aigen_raw_slice *)tile.data[2];
      expect(dates != NULL && dates[0] == 8040 && strides != NULL &&
                 strides[0].length == 2 &&
                 memcmp(tile.base + strides[0].offset, "OK", 2) == 0,
             "compact skip date str tail values");
    }
    aigen_raw_tile_close(reader);

    expect(write_file(input_path, "1\t1992-13-01\tA\r\n"),
           "write compact skip date str bad date");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, skip_date_str_schema, 3, 3, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact skip date str bad date reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 1u, error,
                                             sizeof error),
             "set compact skip date str bad date lazy");
      aigen_raw_tile tile;
      error[0] = 0;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == -1 && strstr(error, "date") != NULL,
             "compact skip date str rejects bad date");
    }
    aigen_raw_tile_close(reader);

    {
      char many[2048];
      size_t offset = 0;
      for (int row = 0; row < 64; ++row)
        offset += (size_t)snprintf(many + offset, sizeof many - offset,
                                   "1\t1992-01-02\tP%02d\n", row);
      expect(offset > 64 && offset < sizeof many &&
                 write_file(input_path, many),
             "write compact skip date str many rows");
      reader = NULL;
      expect(aigen_raw_tile_open(input_path, skip_date_str_schema, 3, 3, 3,
                                 &reader, error, sizeof error) &&
                 reader != NULL,
             "open compact skip date str many reader");
      if (reader != NULL) {
        expect(aigen_raw_tile_set_lazy_compact(reader, 1u, error,
                                               sizeof error),
               "set compact skip date str many lazy");
        uint64_t total = 0;
        int many_ok = 1;
        for (;;) {
          aigen_raw_tile tile;
          int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
          expect(got >= 0, "compact skip date str many next");
          if (got <= 0)
            break;
          const int32_t *dates = (const int32_t *)tile.data[1];
          const aigen_raw_slice *strides =
              (const aigen_raw_slice *)tile.data[2];
          for (uint64_t row = 0; row < tile.rows; ++row) {
            uint64_t physical = total + row;
            char expected[4];
            snprintf(expected, sizeof expected, "P%02d",
                     (int)(physical % 64));
            if (dates == NULL || dates[row] != 8036 || strides == NULL ||
                strides[row].length != 3 ||
                memcmp(tile.base + strides[row].offset, expected, 3) != 0)
              many_ok = 0;
          }
          total += tile.rows;
        }
        expect(many_ok && total == 64,
               "compact skip date str many values");
      }
      aigen_raw_tile_close(reader);
    }

    expect(write_file(input_path, "1\t1992-01-02\n"),
           "write compact skip date str field count");
    reader = NULL;
    expect(aigen_raw_tile_open(input_path, skip_date_str_schema, 3, 3, 2,
                               &reader, error, sizeof error) &&
               reader != NULL,
           "open compact skip date str field count reader");
    if (reader != NULL) {
      expect(aigen_raw_tile_set_lazy_compact(reader, 1u, error,
                                             sizeof error),
             "set compact skip date str field count lazy");
      aigen_raw_tile tile;
      error[0] = 0;
      int got = aigen_raw_tile_next(reader, &tile, error, sizeof error);
      expect(got == -1 && strstr(error, "wrong field count") != NULL,
             "compact skip date str rejects field count");
    }
    aigen_raw_tile_close(reader);
  }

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
