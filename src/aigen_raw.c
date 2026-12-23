#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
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
#define AIGEN_RAW_HUGEPAGE_BYTES (2u << 20)
#ifndef MADV_HUGEPAGE
#define MADV_HUGEPAGE 14
#endif

struct aigen_raw_table {
  aigen_raw_column *columns;
  size_t column_count;
  uint64_t rows;
  uint64_t bytes;
  uint32_t field_count;
  void **values;
  unsigned char *column_mapped;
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

static int parse_i32_field(const char **cursor, const char *limit, int32_t *out) {
  const char *p = *cursor;
  if (p == limit)
    return 0;
  int negative = 0;
  if (*p == '-') {
    negative = 1;
    p++;
  }
  if (p == limit)
    return 0;
  uint64_t magnitude = 0;
  int any_digit = 0;
  while (p < limit && *p == '0') {
    any_digit = 1;
    p++;
  }
  const char *digits = p;
  while (p < limit) {
    unsigned ch = (unsigned char)*p;
    if (ch < '0' || ch > '9')
      break;
    magnitude = magnitude * 10u + (ch - '0');
    p++;
  }
  size_t digit_count = (size_t)(p - digits);
  if (digit_count != 0)
    any_digit = 1;
  if (!any_digit || digit_count > 10u)
    return 0;
  const uint64_t bound =
      negative ? (uint64_t)INT32_MAX + 1u : (uint64_t)INT32_MAX;
  if (magnitude > bound)
    return 0;
  *out = negative
             ? (magnitude == (uint64_t)INT32_MAX + 1u
                    ? INT32_MIN
                    : (int32_t)(-(int64_t)magnitude))
             : (int32_t)magnitude;
  *cursor = p;
  return 1;
}

static int parse_i64_field(const char **cursor, const char *limit, int64_t *out) {
  const char *p = *cursor;
  if (p == limit)
    return 0;
  int negative = 0;
  if (*p == '-') {
    negative = 1;
    p++;
  } else if (*p == '+') {
    p++;
  }
  if (p == limit)
    return 0;
  uint64_t magnitude = 0;
  int any_digit = 0;
  while (p < limit && *p == '0') {
    any_digit = 1;
    p++;
  }
  const char *digits = p;
  while (p < limit) {
    unsigned ch = (unsigned char)*p;
    if (ch < '0' || ch > '9')
      break;
    magnitude = magnitude * 10u + (ch - '0');
    p++;
  }
  size_t digit_count = (size_t)(p - digits);
  if (digit_count != 0)
    any_digit = 1;
  if (!any_digit || digit_count > 19u)
    return 0;
  const uint64_t bound =
      negative ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
  if (magnitude > bound)
    return 0;
  if (negative) {
    *out = magnitude == (uint64_t)INT64_MAX + 1u ? INT64_MIN
                                                 : -(int64_t)magnitude;
  } else {
    *out = (int64_t)magnitude;
  }
  *cursor = p;
  return 1;
}

static int parse_dec2_field(const char **cursor, const char *limit, int64_t *out) {
  const char *p = *cursor;
  if (p == limit)
    return 0;
  int negative = 0;
  if (*p == '-') {
    negative = 1;
    p++;
  } else if (*p == '+') {
    p++;
  }
  if (p == limit)
    return 0;
  uint64_t whole = 0;
  int any_whole = 0;
  while (p < limit && *p == '0') {
    any_whole = 1;
    p++;
  }
  const char *digits = p;
  while (p < limit) {
    unsigned ch = (unsigned char)*p;
    if (ch < '0' || ch > '9')
      break;
    whole = whole * 10u + (ch - '0');
    p++;
  }
  size_t digit_count = (size_t)(p - digits);
  if (digit_count != 0)
    any_whole = 1;
  if (!any_whole || digit_count > 19u)
    return 0;
  uint64_t fraction = 0;
  if (p < limit && *p == '.') {
    p++;
    if (p >= limit || *p < '0' || *p > '9')
      return 0;
    fraction = (uint64_t)(*p - '0');
    p++;
    if (p < limit && *p >= '0' && *p <= '9') {
      fraction = fraction * 10u + (uint64_t)(*p - '0');
      p++;
    } else {
      fraction *= 10u;
    }
  }
  static const uint64_t max_whole = 92233720368547758ull;
  if (whole > max_whole)
    return 0;
  if (whole == max_whole && fraction > (negative ? 8ull : 7ull))
    return 0;
  uint64_t magnitude = whole * 100u + fraction;
  if (negative) {
    *out = magnitude == (uint64_t)INT64_MAX + 1u ? INT64_MIN
                                                 : -(int64_t)magnitude;
  } else {
    *out = (int64_t)magnitude;
  }
  *cursor = p;
  return 1;
}

static int parse_date_field(const char **cursor, const char *limit, int32_t *out) {
  const char *p = *cursor;
  if ((size_t)(limit - p) < 10u || p[4] != '-' || p[7] != '-')
    return 0;
  unsigned d0 = (unsigned char)p[0] - '0';
  unsigned d1 = (unsigned char)p[1] - '0';
  unsigned d2 = (unsigned char)p[2] - '0';
  unsigned d3 = (unsigned char)p[3] - '0';
  unsigned d5 = (unsigned char)p[5] - '0';
  unsigned d6 = (unsigned char)p[6] - '0';
  unsigned d8 = (unsigned char)p[8] - '0';
  unsigned d9 = (unsigned char)p[9] - '0';
  if ((d0 > 9u) | (d1 > 9u) | (d2 > 9u) | (d3 > 9u) | (d5 > 9u) |
      (d6 > 9u) | (d8 > 9u) | (d9 > 9u))
    return 0;
  int year = (int)(d0 * 1000u + d1 * 100u + d2 * 10u + d3);
  int month = (int)(d5 * 10u + d6);
  int day = (int)(d8 * 10u + d9);
  if (month < 1 || month > 12 || day < 1 || day > 31)
    return 0;
  *out = days_from_civil(year, (unsigned)month, (unsigned)day);
  *cursor = p + 10;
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
  while (index + 64u <= length) {
    uint64_t total = 0;
    for (unsigned word_index = 0; word_index < 8u; ++word_index) {
      uint64_t word;
      memcpy(&word, data + index + word_index * 8u, sizeof word);
      word ^= target;
      total += ((word - ones) & ~word & high) >> 7;
    }
    newlines += (total * ones) >> 56;
    index += 64u;
  }
  while (index + 8u <= length) {
    uint64_t word;
    memcpy(&word, data + index, sizeof word);
    word ^= target;
    uint64_t matches = (word - ones) & ~word & high;
    newlines += ((matches >> 7) * ones) >> 56;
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
  table->column_mapped = calloc(column_count, 1);
  if (!table->columns || !table->values || !table->column_mapped) {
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
      size_t needed = (size_t)(rows * width);
      void *value = NULL;
      if (needed >= AIGEN_RAW_HUGEPAGE_BYTES) {
        value = mmap(NULL, needed, PROT_READ | PROT_WRITE,
                     MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (value != MAP_FAILED) {
          table->column_mapped[column] = 1;
          (void)madvise(value, needed, MADV_HUGEPAGE);
        } else {
          value = NULL;
        }
      }
      if (!value)
        value = malloc(needed);
      if (!value) {
        set_error(error, error_capacity, "raw source: allocation failed");
        goto fail;
      }
      table->values[column] = value;
    }
  }

  int32_t field_column[AIGEN_RAW_FIELD_LIMIT];
  aigen_raw_type field_type[AIGEN_RAW_FIELD_LIMIT];
  void *field_target[AIGEN_RAW_FIELD_LIMIT];
  for (uint32_t field = 0; field < field_count; ++field) {
    int32_t column = field_map[field];
    field_column[field] = column;
    if (column >= 0) {
      field_type[field] = table->columns[column].type;
      field_target[field] = table->values[column];
    } else {
      field_type[field] = AIGEN_RAW_STR;
      field_target[field] = NULL;
    }
  }
  const char *cursor = (const char *)data;
  const char *limit = (const char *)data + bytes;
  uint64_t line_number = 0;
  while (line_number < rows) {
    const char *p = cursor;
    for (uint32_t field = 0; field < field_count; ++field) {
      const int last = field + 1u == field_count;
      const int32_t column = field_column[field];
      const aigen_raw_type type = field_type[field];
      const char *field_start = p;
      if (column < 0 || type == AIGEN_RAW_STR) {
        const char *q = p;
        while (q < limit && *q != '\t' && *q != '\n')
          q++;
        const char *field_end = q;
        if (last) {
          if (q < limit && *q == '\t')
            goto field_count_error;
          if (field_end > field_start && field_end[-1] == '\r')
            field_end--;
          if (column >= 0) {
            aigen_raw_slice *slices = field_target[field];
            slices[line_number].offset =
                (uint32_t)(field_start - table->base);
            slices[line_number].length = (uint32_t)(field_end - field_start);
          }
          p = q < limit ? q + 1 : limit;
        } else {
          if (q >= limit || *q != '\t')
            goto field_count_error;
          if (column >= 0) {
            aigen_raw_slice *slices = field_target[field];
            slices[line_number].offset =
                (uint32_t)(field_start - table->base);
            slices[line_number].length = (uint32_t)(field_end - field_start);
          }
          p = q + 1;
        }
      } else {
        const char *q = p;
        int ok = 0;
        if (type == AIGEN_RAW_DEC2) {
          int64_t value = 0;
          ok = parse_dec2_field(&q, limit, &value);
          if (ok)
            ((int64_t *)field_target[field])[line_number] = value;
        } else if (type == AIGEN_RAW_I32) {
          int32_t value = 0;
          ok = parse_i32_field(&q, limit, &value);
          if (ok)
            ((int32_t *)field_target[field])[line_number] = value;
        } else if (type == AIGEN_RAW_DATE) {
          int32_t value = 0;
          ok = parse_date_field(&q, limit, &value);
          if (ok)
            ((int32_t *)field_target[field])[line_number] = value;
        } else if (type == AIGEN_RAW_I64) {
          int64_t value = 0;
          ok = parse_i64_field(&q, limit, &value);
          if (ok)
            ((int64_t *)field_target[field])[line_number] = value;
        } else {
          while (q < limit && *q != '\t' && *q != '\n')
            q++;
          const char *field_end = q;
          if (last && field_end > field_start && field_end[-1] == '\r')
            field_end--;
          double value = 0.0;
          ok = parse_f64(field_start, field_end, &value);
          if (ok)
            ((double *)field_target[field])[line_number] = value;
        }
        if (!ok) {
          if (error && error_capacity)
            snprintf(error, error_capacity,
                     "raw source: %s line %llu column %s is not %s", path,
                     (unsigned long long)(line_number + 1),
                     table->columns[column].name,
                     type == AIGEN_RAW_I32 ? "i32"
                     : type == AIGEN_RAW_DATE ? "date"
                     : type == AIGEN_RAW_F64 ? "f64"
                                             : "numeric");
          goto fail;
        }
        if (q < limit && *q != '\t' && *q != '\n' && *q != '\r') {
          if (error && error_capacity)
            snprintf(error, error_capacity,
                     "raw source: %s line %llu column %s is not numeric",
                     path, (unsigned long long)(line_number + 1),
                     table->columns[column].name);
          goto fail;
        }
        if (!last) {
          if (q >= limit || *q != '\t')
            goto field_count_error;
          p = q + 1;
        } else {
          if (q < limit && *q == '\t')
            goto field_count_error;
          if (q < limit && *q == '\r') {
            if (q + 1 == limit) {
              p = limit;
            } else if (q[1] == '\n') {
              p = q + 2;
            } else {
              if (error && error_capacity)
                snprintf(error, error_capacity,
                         "raw source: %s line %llu column %s is not numeric",
                         path, (unsigned long long)(line_number + 1),
                         table->columns[column].name);
              goto fail;
            }
          } else if (q < limit && *q == '\n') {
            p = q + 1;
          } else if (q < limit) {
            if (error && error_capacity)
              snprintf(error, error_capacity,
                       "raw source: %s line %llu column %s is not numeric",
                       path, (unsigned long long)(line_number + 1),
                       table->columns[column].name);
            goto fail;
          } else {
            p = limit;
          }
        }
      }
    }
    cursor = p;
    line_number++;
  }
  *out = table;
  return 1;

field_count_error:
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", path,
             (unsigned long long)(line_number + 1));
fail:
  aigen_raw_close(table);
  return 0;
}

void aigen_raw_close(aigen_raw_table *table) {
  if (!table)
    return;
  if (table->values) {
    for (size_t column = 0; column < table->column_count; ++column) {
      if (table->column_mapped && table->column_mapped[column]) {
        size_t width = type_width(table->columns[column].type);
        (void)munmap(table->values[column], (size_t)(table->rows * width));
      } else {
        free(table->values[column]);
      }
    }
    free(table->values);
  }
  free(table->column_mapped);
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
