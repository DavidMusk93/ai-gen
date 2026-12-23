#define _POSIX_C_SOURCE 200809L
#include "aigen_raw.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define AIGEN_RAW_FIELD_LIMIT 64u

struct aigen_raw_table {
  aigen_raw_column *columns;
  size_t column_count;
  uint64_t rows;
  uint64_t bytes;
  uint32_t field_count;
  void **values;
  const char *base;
  unsigned char *owned;
  int mapped;
};

static void set_error(char *error, size_t capacity, const char *message) {
  if (capacity && error)
    snprintf(error, capacity, "%s", message);
}

static int days_from_civil(int year, unsigned month, unsigned day) {
  year -= month <= 2;
  int era = (year >= 0 ? year : year - 399) / 400;
  unsigned yoe = (unsigned)(year - era * 400);
  unsigned doy = (153u * (month + (month > 2 ? -3 : 9)) + 2u) / 5u + day - 1u;
  unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
  return era * 146097 + (int)doe - 719468;
}

static int parse_i32(const char *start, const char *end, int32_t *out) {
  const char *cursor = start;
  if (cursor == end)
    return 0;
  int negative = 0;
  if (*cursor == '-') {
    negative = 1;
    cursor++;
  }
  if (cursor == end)
    return 0;
  uint64_t magnitude = 0;
  const uint64_t limit = negative ? (uint64_t)INT32_MAX + 1u : (uint64_t)INT32_MAX;
  while (cursor < end) {
    unsigned digit = (unsigned)(*cursor - '0');
    if (digit > 9u)
      return 0;
    if (magnitude > (limit - digit) / 10u)
      return 0;
    magnitude = magnitude * 10u + digit;
    cursor++;
  }
  *out = negative ? (int32_t)(-(int64_t)magnitude) : (int32_t)magnitude;
  return 1;
}

static int parse_i64(const char *start, const char *end, int64_t *out) {
  const char *cursor = start;
  if (cursor == end)
    return 0;
  int negative = 0;
  if (*cursor == '-') {
    negative = 1;
    cursor++;
  } else if (*cursor == '+') {
    cursor++;
  }
  if (cursor == end)
    return 0;
  uint64_t magnitude = 0;
  const uint64_t limit = negative ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
  while (cursor < end) {
    unsigned digit = (unsigned)(*cursor - '0');
    if (digit > 9u)
      return 0;
    if (magnitude > (limit - digit) / 10u)
      return 0;
    magnitude = magnitude * 10u + digit;
    cursor++;
  }
  if (negative) {
    *out = magnitude == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)magnitude;
  } else {
    *out = (int64_t)magnitude;
  }
  return 1;
}

static int parse_dec2(const char *start, const char *end, int64_t *out) {
  const char *cursor = start;
  if (cursor == end)
    return 0;
  int negative = 0;
  if (*cursor == '-') {
    negative = 1;
    cursor++;
  } else if (*cursor == '+') {
    cursor++;
  }
  if (cursor == end)
    return 0;
  uint64_t whole = 0;
  size_t whole_digits = 0;
  while (cursor < end && *cursor >= '0' && *cursor <= '9') {
    unsigned digit = (unsigned)(*cursor - '0');
    if (whole > (UINT64_MAX - digit) / 10u)
      return 0;
    whole = whole * 10u + digit;
    whole_digits++;
    cursor++;
  }
  if (whole_digits == 0)
    return 0;
  uint64_t fraction = 0;
  size_t fraction_digits = 0;
  if (cursor < end && *cursor == '.') {
    cursor++;
    while (cursor < end && *cursor >= '0' && *cursor <= '9') {
      if (fraction_digits >= 2u)
        return 0;
      fraction = fraction * 10u + (unsigned)(*cursor - '0');
      fraction_digits++;
      cursor++;
    }
    if (fraction_digits == 0)
      return 0;
  }
  if (cursor != end)
    return 0;
  while (fraction_digits < 2u) {
    fraction *= 10u;
    fraction_digits++;
  }
  const uint64_t limit =
      negative ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
  if (whole > (limit - fraction) / 100u)
    return 0;
  uint64_t magnitude = whole * 100u + fraction;
  if (negative) {
    *out = magnitude == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)magnitude;
  } else {
    *out = (int64_t)magnitude;
  }
  return 1;
}

static int parse_date(const char *start, const char *end, int32_t *out) {
  if ((size_t)(end - start) != 10u || start[4] != '-' || start[7] != '-')
    return 0;
  int values[3] = {0, 0, 0};
  const int starts[3] = {0, 5, 8};
  const int lengths[3] = {4, 2, 2};
  for (int part = 0; part < 3; ++part) {
    for (int i = 0; i < lengths[part]; ++i) {
      char ch = start[starts[part] + i];
      if (ch < '0' || ch > '9')
        return 0;
      values[part] = values[part] * 10 + (ch - '0');
    }
  }
  if (values[1] < 1 || values[1] > 12 || values[2] < 1 || values[2] > 31)
    return 0;
  *out = days_from_civil(values[0], (unsigned)values[1], (unsigned)values[2]);
  return 1;
}

static int parse_f64(const char *start, const char *end, double *out) {
  size_t length = (size_t)(end - start);
  if (length == 0 || length >= 128u)
    return 0;
  char copy[128];
  memcpy(copy, start, length);
  copy[length] = '\0';
  char *parse_end = NULL;
  errno = 0;
  double value = strtod(copy, &parse_end);
  if (errno != 0 || parse_end != copy + length)
    return 0;
  *out = value;
  return 1;
}

static uint64_t count_lines(const unsigned char *data, size_t length) {
  if (length == 0)
    return 0;
  uint64_t newlines = 0;
  size_t index = 0;
  const uint64_t ones = 0x0101010101010101ull;
  const uint64_t high = 0x8080808080808080ull;
  const uint64_t target = 0x0a0a0a0a0a0a0a0aull;
  while (index + 8u <= length) {
    uint64_t word;
    memcpy(&word, data + index, sizeof word);
    word ^= target;
    newlines += (uint64_t)__builtin_popcountll((word - ones) & ~word & high);
    index += 8u;
  }
  while (index < length) {
    newlines += data[index] == '\n';
    index++;
  }
  return newlines + (data[length - 1] != '\n');
}

static int row_count_overflows(uint64_t rows, size_t width) {
  return width != 0 && rows > (uint64_t)(SIZE_MAX / width);
}

static size_t type_width(aigen_raw_type type) {
  switch (type) {
  case AIGEN_RAW_I32:
  case AIGEN_RAW_DATE:
    return sizeof(int32_t);
  case AIGEN_RAW_I64:
  case AIGEN_RAW_DEC2:
    return sizeof(int64_t);
  case AIGEN_RAW_F64:
    return sizeof(double);
  case AIGEN_RAW_STR:
    return sizeof(aigen_raw_slice);
  }
  return 0;
}

int aigen_raw_open(const char *path, const aigen_raw_column *columns,
                   size_t column_count, uint32_t field_count,
                   aigen_raw_table **out, char *error, size_t error_capacity) {
  if (out)
    *out = NULL;
  if (!path || !columns || column_count == 0 || column_count > AIGEN_RAW_FIELD_LIMIT ||
      field_count == 0 || field_count > AIGEN_RAW_FIELD_LIMIT || !out) {
    set_error(error, error_capacity, "raw source: invalid arguments");
    return 0;
  }
  int32_t field_map[AIGEN_RAW_FIELD_LIMIT];
  for (uint32_t field = 0; field < field_count; ++field)
    field_map[field] = -1;
  for (size_t column = 0; column < column_count; ++column) {
    if (columns[column].field >= field_count ||
        field_map[columns[column].field] != -1) {
      set_error(error, error_capacity, "raw source: invalid field mapping");
      return 0;
    }
    field_map[columns[column].field] = (int32_t)column;
  }

  int descriptor = open(path, O_RDONLY);
  if (descriptor < 0) {
    if (error && error_capacity)
      snprintf(error, error_capacity, "raw source: cannot open %s: %s", path,
               strerror(errno));
    return 0;
  }
  struct stat status;
  if (fstat(descriptor, &status) != 0 || !S_ISREG(status.st_mode)) {
    close(descriptor);
    set_error(error, error_capacity, "raw source: not a regular file");
    return 0;
  }
  uint64_t bytes = (uint64_t)status.st_size;
  if (bytes > UINT32_MAX) {
    close(descriptor);
    set_error(error, error_capacity, "raw source: file exceeds slice range");
    return 0;
  }
  const unsigned char *data = NULL;
  unsigned char *owned = NULL;
  int mapped = 0;
  if (bytes > 0) {
    void *mapping = mmap(NULL, (size_t)bytes, PROT_READ, MAP_PRIVATE, descriptor, 0);
    if (mapping != MAP_FAILED) {
      data = mapping;
      mapped = 1;
      (void)posix_madvise(mapping, (size_t)bytes, POSIX_MADV_SEQUENTIAL);
    } else {
      owned = malloc((size_t)bytes);
      if (!owned) {
        close(descriptor);
        set_error(error, error_capacity, "raw source: allocation failed");
        return 0;
      }
      size_t offset = 0;
      while (offset < (size_t)bytes) {
        ssize_t got = read(descriptor, owned + offset, (size_t)bytes - offset);
        if (got <= 0) {
          if (got < 0 && errno == EINTR)
            continue;
          free(owned);
          close(descriptor);
          set_error(error, error_capacity, "raw source: read failed");
          return 0;
        }
        offset += (size_t)got;
      }
      data = owned;
    }
  }
  close(descriptor);

  aigen_raw_table *table = calloc(1, sizeof(*table));
  if (!table) {
    if (mapped)
      munmap((void *)data, (size_t)bytes);
    free(owned);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  table->columns = calloc(column_count, sizeof(*table->columns));
  table->values = calloc(column_count, sizeof(*table->values));
  if (!table->columns || !table->values) {
    if (mapped)
      munmap((void *)data, (size_t)bytes);
    free(owned);
    table->rows = 0;
    table->bytes = 0;
    aigen_raw_close(table);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  for (size_t column = 0; column < column_count; ++column)
    table->columns[column] = columns[column];
  table->column_count = column_count;
  table->field_count = field_count;
  table->bytes = bytes;
  table->base = (const char *)data;
  table->owned = owned;
  table->mapped = mapped;

  uint64_t rows = count_lines(data, (size_t)bytes);
  table->rows = rows;
  if (rows > 0) {
    for (size_t column = 0; column < column_count; ++column) {
      size_t width = type_width(table->columns[column].type);
      if (row_count_overflows(rows, width)) {
        set_error(error, error_capacity, "raw source: table too large");
        goto fail;
      }
      table->values[column] = malloc((size_t)(rows * width));
      if (!table->values[column]) {
        set_error(error, error_capacity, "raw source: allocation failed");
        goto fail;
      }
    }
  }

  const char *cursor = (const char *)data;
  const char *limit = (const char *)data + bytes;
  uint64_t line_number = 0;
  while (line_number < rows) {
    const char *line_start = cursor;
    const char *line_end = NULL;
    if (cursor < limit) {
      const char *newline = memchr(cursor, '\n', (size_t)(limit - cursor));
      line_end = newline ? newline : limit;
      cursor = newline ? newline + 1 : limit;
    } else {
      line_end = cursor;
    }
    if (line_end > line_start && line_end[-1] == '\r')
      line_end--;
    const char *field_cursor = line_start;
    for (uint32_t field = 0; field < field_count; ++field) {
      const char *field_start = field_cursor;
      const char *field_end = NULL;
      if (field + 1u == field_count) {
        if (memchr(field_cursor, '\t', (size_t)(line_end - field_cursor))) {
          if (error && error_capacity)
            snprintf(error, error_capacity,
                     "raw source: %s line %llu has wrong field count", path,
                     (unsigned long long)(line_number + 1));
          goto fail;
        }
        field_end = line_end;
      } else {
        const char *tab = memchr(field_cursor, '\t',
                                 (size_t)(line_end - field_cursor));
        if (!tab) {
          if (error && error_capacity)
            snprintf(error, error_capacity,
                     "raw source: %s line %llu has wrong field count", path,
                     (unsigned long long)(line_number + 1));
          goto fail;
        }
        field_end = tab;
        field_cursor = tab + 1;
      }
      int32_t column = field_map[field];
      if (column >= 0) {
        void *target = table->values[column];
        switch (table->columns[column].type) {
        case AIGEN_RAW_I32: {
          if (!parse_i32(field_start, field_end,
                         &((int32_t *)target)[line_number])) {
            if (error && error_capacity)
              snprintf(error, error_capacity,
                       "raw source: %s line %llu column %s is not i32", path,
                       (unsigned long long)(line_number + 1),
                       table->columns[column].name);
            goto fail;
          }
          break;
        }
        case AIGEN_RAW_I64:
        case AIGEN_RAW_DEC2: {
          int ok = table->columns[column].type == AIGEN_RAW_DEC2
                       ? parse_dec2(field_start, field_end,
                                    &((int64_t *)target)[line_number])
                       : parse_i64(field_start, field_end,
                                   &((int64_t *)target)[line_number]);
          if (!ok) {
            if (error && error_capacity)
              snprintf(error, error_capacity,
                       "raw source: %s line %llu column %s is not numeric",
                       path, (unsigned long long)(line_number + 1),
                       table->columns[column].name);
            goto fail;
          }
          break;
        }
        case AIGEN_RAW_F64:
          if (!parse_f64(field_start, field_end,
                         &((double *)target)[line_number])) {
            if (error && error_capacity)
              snprintf(error, error_capacity,
                       "raw source: %s line %llu column %s is not f64", path,
                       (unsigned long long)(line_number + 1),
                       table->columns[column].name);
            goto fail;
          }
          break;
        case AIGEN_RAW_DATE:
          if (!parse_date(field_start, field_end,
                          &((int32_t *)target)[line_number])) {
            if (error && error_capacity)
              snprintf(error, error_capacity,
                       "raw source: %s line %llu column %s is not date", path,
                       (unsigned long long)(line_number + 1),
                       table->columns[column].name);
            goto fail;
          }
          break;
        case AIGEN_RAW_STR: {
          aigen_raw_slice *slices = target;
          slices[line_number].offset = (uint32_t)(field_start - table->base);
          slices[line_number].length = (uint32_t)(field_end - field_start);
          break;
        }
        }
      }
    }
    line_number++;
  }
  *out = table;
  return 1;

fail:
  aigen_raw_close(table);
  return 0;
}

void aigen_raw_close(aigen_raw_table *table) {
  if (!table)
    return;
  if (table->values) {
    for (size_t column = 0; column < table->column_count; ++column)
      free(table->values[column]);
    free(table->values);
  }
  free(table->columns);
  if (table->mapped && table->base && table->bytes > 0)
    munmap((void *)table->base, (size_t)table->bytes);
  free(table->owned);
  free(table);
}

uint64_t aigen_raw_rows(const aigen_raw_table *table) {
  return table ? table->rows : 0;
}

uint64_t aigen_raw_bytes(const aigen_raw_table *table) {
  return table ? table->bytes : 0;
}

const char *aigen_raw_base(const aigen_raw_table *table) {
  return table ? table->base : NULL;
}

aigen_raw_type aigen_raw_type_of(const aigen_raw_table *table, size_t column) {
  if (!table || column >= table->column_count)
    return AIGEN_RAW_I32;
  return table->columns[column].type;
}

const void *aigen_raw_data(const aigen_raw_table *table, size_t column) {
  if (!table || column >= table->column_count)
    return NULL;
  return table->values[column];
}

const char *aigen_raw_name(const aigen_raw_table *table, size_t column) {
  if (!table || column >= table->column_count)
    return NULL;
  return table->columns[column].name;
}

static const void *typed_data(const aigen_raw_table *table, size_t column,
                              aigen_raw_type type) {
  if (!table || column >= table->column_count ||
      table->columns[column].type != type)
    return NULL;
  return table->values[column];
}

const int32_t *aigen_raw_i32(const aigen_raw_table *table, size_t column) {
  return typed_data(table, column, AIGEN_RAW_I32);
}

const int32_t *aigen_raw_date(const aigen_raw_table *table, size_t column) {
  return typed_data(table, column, AIGEN_RAW_DATE);
}

const int64_t *aigen_raw_i64(const aigen_raw_table *table, size_t column) {
  return typed_data(table, column, AIGEN_RAW_I64);
}

const int64_t *aigen_raw_dec2(const aigen_raw_table *table, size_t column) {
  return typed_data(table, column, AIGEN_RAW_DEC2);
}

const double *aigen_raw_f64(const aigen_raw_table *table, size_t column) {
  return typed_data(table, column, AIGEN_RAW_F64);
}

const aigen_raw_slice *aigen_raw_slices(const aigen_raw_table *table,
                                        size_t column) {
  return typed_data(table, column, AIGEN_RAW_STR);
}

const char *aigen_raw_text(const aigen_raw_table *table, size_t column,
                           uint64_t row, size_t *length) {
  const aigen_raw_slice *slices = aigen_raw_slices(table, column);
  if (!slices || row >= table->rows) {
    if (length)
      *length = 0;
    return NULL;
  }
  if (length)
    *length = slices[row].length;
  return table->base + slices[row].offset;
}
