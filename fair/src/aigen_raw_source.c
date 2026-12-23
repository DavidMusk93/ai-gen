#define _POSIX_C_SOURCE 200809L
#include "aigen_raw_source.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

struct aigen_raw_table {
  aigen_raw_column *columns;
  size_t column_count;
  uint64_t rows;
  uint64_t capacity;
  void **values;
  char *data;
  size_t data_size;
  char *tail;
  uint64_t bytes;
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

static const char *parse_i32(const char *p, const char *end, int32_t *out) {
  int negative = 0;
  if (p < end && (*p == '-' || *p == '+')) {
    negative = *p == '-';
    ++p;
  }
  uint64_t value = 0;
  int digits = 0;
  while (p < end) {
    unsigned digit = (unsigned)(*p - '0');
    if (digit > 9)
      break;
    if (++digits > 10)
      return NULL;
    value = value * 10u + digit;
    ++p;
  }
  if (!digits)
    return NULL;
  const uint64_t limit = negative ? 2147483648ull : 2147483647ull;
  if (value > limit)
    return NULL;
  if (negative)
    *out = value == 2147483648ull ? INT32_MIN : -(int32_t)value;
  else
    *out = (int32_t)value;
  return p;
}

static const char *parse_i64(const char *p, const char *end, int64_t *out) {
  int negative = 0;
  if (p < end && (*p == '-' || *p == '+')) {
    negative = *p == '-';
    ++p;
  }
  uint64_t value = 0;
  int digits = 0;
  while (p < end) {
    unsigned digit = (unsigned)(*p - '0');
    if (digit > 9)
      break;
    if (++digits > 19)
      return NULL;
    value = value * 10u + digit;
    ++p;
  }
  if (!digits)
    return NULL;
  const uint64_t limit =
      negative ? (uint64_t)INT64_MAX + 1u : (uint64_t)INT64_MAX;
  if (value > limit)
    return NULL;
  if (negative)
    *out = value == (uint64_t)INT64_MAX + 1u ? INT64_MIN : -(int64_t)value;
  else
    *out = (int64_t)value;
  return p;
}

static const char *parse_dec2(const char *p, const char *end, int64_t *out) {
  int negative = 0;
  if (p < end && (*p == '-' || *p == '+')) {
    negative = *p == '-';
    ++p;
  }
  uint64_t whole = 0;
  int whole_digits = 0;
  while (p < end) {
    unsigned digit = (unsigned)(*p - '0');
    if (digit > 9)
      break;
    if (++whole_digits > 18)
      return NULL;
    whole = whole * 10u + digit;
    ++p;
  }
  if (!whole_digits)
    return NULL;
  const uint64_t max_whole = (uint64_t)INT64_MAX / 100u;
  if (whole > max_whole)
    return NULL;
  uint64_t fraction = 0;
  int fraction_digits = 0;
  if (p < end && *p == '.') {
    ++p;
    if (p + 1 < end) {
      unsigned d0 = (unsigned)(p[0] - '0');
      unsigned d1 = (unsigned)(p[1] - '0');
      if (d0 <= 9 && d1 <= 9) {
        if (p + 2 < end && (unsigned)(p[2] - '0') <= 9)
          return NULL;
        fraction = d0 * 10u + d1;
        fraction_digits = 2;
        p += 2;
      }
    }
    while (fraction_digits < 2 && p < end) {
      unsigned digit = (unsigned)(*p - '0');
      if (digit > 9)
        break;
      if (fraction_digits >= 2)
        return NULL;
      fraction = fraction * 10u + digit;
      ++fraction_digits;
      ++p;
    }
    if (!fraction_digits)
      return NULL;
    if (p < end && (unsigned)(*p - '0') <= 9)
      return NULL;
  }
  while (fraction_digits < 2) {
    fraction *= 10u;
    ++fraction_digits;
  }
  if (whole > max_whole || (whole == max_whole && fraction > 7u))
    return NULL;
  uint64_t cents = whole * 100u + fraction;
  if (negative)
    *out = cents ? -(int64_t)cents : 0;
  else
    *out = (int64_t)cents;
  return p;
}

static const char *parse_date(const char *p, const char *end, int32_t *out) {
  if ((size_t)(end - p) < 10 || p[4] != '-' || p[7] != '-')
    return NULL;
  unsigned d0 = (unsigned)(p[0] - '0');
  unsigned d1 = (unsigned)(p[1] - '0');
  unsigned d2 = (unsigned)(p[2] - '0');
  unsigned d3 = (unsigned)(p[3] - '0');
  unsigned d4 = (unsigned)(p[5] - '0');
  unsigned d5 = (unsigned)(p[6] - '0');
  unsigned d6 = (unsigned)(p[8] - '0');
  unsigned d7 = (unsigned)(p[9] - '0');
  if (d0 > 9 || d1 > 9 || d2 > 9 || d3 > 9 || d4 > 9 || d5 > 9 || d6 > 9 ||
      d7 > 9)
    return NULL;
  unsigned month = d4 * 10u + d5;
  unsigned day = d6 * 10u + d7;
  if (month < 1 || month > 12 || day < 1 || day > 31)
    return NULL;
  int year = (int)(d0 * 1000u + d1 * 100u + d2 * 10u + d3);
  *out = days_from_civil(year, month, day);
  return p + 10;
}

static const char *parse_f64(const char *start, const char *end, double *out) {
  const char *p = start;
  while (p < end && *p != '\t' && *p != '\n' && *p != '\r')
    ++p;
  size_t length = (size_t)(p - start);
  if (!length)
    return NULL;
  char stack[128];
  char *buffer = length < sizeof(stack) ? stack : malloc(length + 1);
  if (!buffer)
    return NULL;
  memcpy(buffer, start, length);
  buffer[length] = '\0';
  char *parse_end = NULL;
  errno = 0;
  double value = strtod(buffer, &parse_end);
  int ok = !errno && parse_end == buffer + length;
  if (buffer != stack)
    free(buffer);
  if (!ok)
    return NULL;
  *out = value;
  return p;
}

static void set_field_error(char *error, size_t capacity, const char *path,
                            uint64_t line, const char *column,
                            const char *kind) {
  if (capacity && error)
    snprintf(error, capacity, "raw source: %s line %llu column %s is not %s",
             path, (unsigned long long)line, column, kind);
}

static void set_shape_error(char *error, size_t capacity, const char *path,
                            uint64_t line) {
  if (capacity && error)
    snprintf(error, capacity,
             "raw source: %s line %llu has wrong field count", path,
             (unsigned long long)line);
}

static const char *skip_leading_blank(const char *data, const char *end) {
  if (data < end && *data == '\n')
    return data + 1;
  if (end - data >= 2 && data[0] == '\r' && data[1] == '\n')
    return data + 2;
  return data;
}

static size_t column_width(aigen_raw_type type) {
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
    return sizeof(char *);
  }
  return 0;
}

static int allocate_columns(aigen_raw_table *table, const char *path,
                            char *error, size_t error_capacity) {
  for (size_t column = 0; column < table->column_count; ++column) {
    size_t width = column_width(table->columns[column].type);
    if (width && table->capacity > SIZE_MAX / width) {
      if (error && error_capacity)
        snprintf(error, error_capacity, "raw source: %s is too large", path);
      return 0;
    }
    size_t bytes =
        table->capacity ? (size_t)table->capacity * width : 1u;
    table->values[column] = malloc(bytes);
    if (!table->values[column]) {
      set_error(error, error_capacity, "raw source: allocation failed");
      return 0;
    }
  }
  return 1;
}

static int grow_columns(aigen_raw_table *table, const char *path, char *error,
                        size_t error_capacity) {
  uint64_t capacity = table->capacity ? table->capacity * 2u : 1024u;
  if (capacity < table->capacity) {
    set_error(error, error_capacity, "raw source: table too large");
    return 0;
  }
  for (size_t column = 0; column < table->column_count; ++column) {
    size_t width = column_width(table->columns[column].type);
    if (width && capacity > SIZE_MAX / width) {
      if (error && error_capacity)
        snprintf(error, error_capacity, "raw source: %s is too large", path);
      return 0;
    }
    void *resized =
        realloc(table->values[column], (size_t)capacity * width);
    if (!resized) {
      set_error(error, error_capacity, "raw source: allocation failed");
      return 0;
    }
    table->values[column] = resized;
  }
  table->capacity = capacity;
  return 1;
}

static uint64_t estimate_rows(const char *start, const char *end,
                              size_t size) {
  if (start >= end)
    return 0;
  const char *newline =
      memchr(start, '\n', (size_t)(end - start));
  size_t first_length =
      newline ? (size_t)(newline - start) : (size_t)(end - start);
  if (!first_length)
    first_length = 16;
  uint64_t estimate = (uint64_t)size / first_length + 1024u;
  estimate += estimate / 10u;
  return estimate;
}

static inline int expect_tab(const char **cursor, const char *p,
                             const char *end, const char *path, uint64_t line,
                             char *error, size_t error_capacity) {
  if (p < end && *p == '\t') {
    *cursor = p + 1;
    return 1;
  }
  set_shape_error(error, error_capacity, path, line);
  return 0;
}

static inline int expect_line_end(const char **cursor, const char *p,
                                  const char *end, const char *path,
                                  uint64_t line, char *error,
                                  size_t error_capacity) {
  if (p == end) {
    *cursor = p;
    return 1;
  }
  if (*p == '\n') {
    *cursor = p + 1;
    return 1;
  }
  if (*p == '\r' && (p + 1 == end || p[1] == '\n')) {
    *cursor = p + 1 == end ? p + 1 : p + 2;
    return 1;
  }
  set_shape_error(error, error_capacity, path, line);
  return 0;
}

static inline const char *parse_i32_at(const char *p, const char *end,
                                       const char *path, uint64_t line,
                                       const char *name, char *error,
                                       size_t error_capacity, int32_t *out) {
  const char *next = parse_i32(p, end, out);
  if (!next)
    set_field_error(error, error_capacity, path, line, name, "i32");
  return next;
}

static inline const char *parse_date_at(const char *p, const char *end,
                                        const char *path, uint64_t line,
                                        const char *name, char *error,
                                        size_t error_capacity, int32_t *out) {
  const char *next = parse_date(p, end, out);
  if (!next)
    set_field_error(error, error_capacity, path, line, name, "date");
  return next;
}

static inline const char *parse_dec2_at(const char *p, const char *end,
                                        const char *path, uint64_t line,
                                        const char *name, char *error,
                                        size_t error_capacity, int64_t *out) {
  const char *next = parse_dec2(p, end, out);
  if (!next)
    set_field_error(error, error_capacity, path, line, name, "numeric");
  return next;
}

static int parse_fixed3(aigen_raw_table *table, const char *cursor,
                        const char *end, const char *path,
                        uint64_t header_offset, int tail_dec2, char *error,
                        size_t error_capacity) {
  int32_t *c0 = table->values[0];
  int32_t *c1 = table->values[1];
  int32_t *c2_i32 = tail_dec2 ? NULL : table->values[2];
  int64_t *c2_i64 = tail_dec2 ? table->values[2] : NULL;
  uint64_t row = 0;
  while (cursor < end) {
    if (row == table->capacity) {
      if (!grow_columns(table, path, error, error_capacity))
        return 0;
      c0 = table->values[0];
      c1 = table->values[1];
      c2_i32 = tail_dec2 ? NULL : table->values[2];
      c2_i64 = tail_dec2 ? table->values[2] : NULL;
    }
    uint64_t line = row + 1 + header_offset;
    int32_t v0 = 0, v1 = 0;
    const char *p = parse_i32_at(cursor, end, path, line,
                                 table->columns[0].name, error, error_capacity,
                                 &v0);
    if (!p || !expect_tab(&cursor, p, end, path, line, error, error_capacity))
      return 0;
    p = parse_i32_at(cursor, end, path, line, table->columns[1].name, error,
                     error_capacity, &v1);
    if (!p || !expect_tab(&cursor, p, end, path, line, error, error_capacity))
      return 0;
    c0[row] = v0;
    c1[row] = v1;
    if (tail_dec2) {
      int64_t v2 = 0;
      p = parse_dec2_at(cursor, end, path, line, table->columns[2].name,
                        error, error_capacity, &v2);
      if (!p)
        return 0;
      c2_i64[row] = v2;
    } else {
      int32_t v2 = 0;
      p = parse_i32_at(cursor, end, path, line, table->columns[2].name,
                       error, error_capacity, &v2);
      if (!p)
        return 0;
      c2_i32[row] = v2;
    }
    if (!expect_line_end(&cursor, p, end, path, line, error, error_capacity))
      return 0;
    ++row;
  }
  table->rows = row;
  return 1;
}

static int parse_fixed4(aigen_raw_table *table, const char *cursor,
                        const char *end, const char *path,
                        uint64_t header_offset, int tail_is_date, char *error,
                        size_t error_capacity) {
  int32_t *c0 = table->values[0];
  int32_t *c1 = table->values[1];
  int32_t *c2 = table->values[2];
  int32_t *c3_i32 = tail_is_date ? table->values[3] : NULL;
  int64_t *c3_i64 = tail_is_date ? NULL : table->values[3];
  uint64_t row = 0;
  while (cursor < end) {
    if (row == table->capacity) {
      if (!grow_columns(table, path, error, error_capacity))
        return 0;
      c0 = table->values[0];
      c1 = table->values[1];
      c2 = table->values[2];
      c3_i32 = tail_is_date ? table->values[3] : NULL;
      c3_i64 = tail_is_date ? NULL : table->values[3];
    }
    uint64_t line = row + 1 + header_offset;
    int32_t v0 = 0, v1 = 0, v2 = 0;
    const char *p = parse_i32_at(cursor, end, path, line,
                                 table->columns[0].name, error, error_capacity,
                                 &v0);
    if (!p || !expect_tab(&cursor, p, end, path, line, error, error_capacity))
      return 0;
    p = parse_i32_at(cursor, end, path, line, table->columns[1].name, error,
                     error_capacity, &v1);
    if (!p || !expect_tab(&cursor, p, end, path, line, error, error_capacity))
      return 0;
    p = parse_date_at(cursor, end, path, line, table->columns[2].name, error,
                      error_capacity, &v2);
    if (!p || !expect_tab(&cursor, p, end, path, line, error, error_capacity))
      return 0;
    c0[row] = v0;
    c1[row] = v1;
    c2[row] = v2;
    if (tail_is_date) {
      int32_t v3 = 0;
      p = parse_date_at(cursor, end, path, line, table->columns[3].name,
                        error, error_capacity, &v3);
      if (!p)
        return 0;
      c3_i32[row] = v3;
    } else {
      int64_t v3 = 0;
      p = parse_dec2_at(cursor, end, path, line, table->columns[3].name,
                        error, error_capacity, &v3);
      if (!p)
        return 0;
      c3_i64[row] = v3;
    }
    if (!expect_line_end(&cursor, p, end, path, line, error, error_capacity))
      return 0;
    ++row;
  }
  table->rows = row;
  return 1;
}

static int parse_table(aigen_raw_table *table, char *data, size_t size,
                       const char *path, char *error, size_t error_capacity) {
  if (!size) {
    table->capacity = 0;
    return allocate_columns(table, path, error, error_capacity);
  }
  const char *end = data + size;
  const char *start = skip_leading_blank(data, end);
  uint64_t header_offset = start != data ? 1 : 0;
  table->capacity = estimate_rows(start, end, size);
  if (!allocate_columns(table, path, error, error_capacity))
    return 0;
  if (table->column_count == 3 &&
      table->columns[0].type == AIGEN_RAW_I32 &&
      table->columns[1].type == AIGEN_RAW_I32 &&
      (table->columns[2].type == AIGEN_RAW_I32 ||
       table->columns[2].type == AIGEN_RAW_DEC2)) {
    return parse_fixed3(table, start, end, path, header_offset,
                        table->columns[2].type == AIGEN_RAW_DEC2, error,
                        error_capacity);
  }
  if (table->column_count == 4 &&
      table->columns[0].type == AIGEN_RAW_I32 &&
      table->columns[1].type == AIGEN_RAW_I32 &&
      table->columns[2].type == AIGEN_RAW_DATE &&
      (table->columns[3].type == AIGEN_RAW_DATE ||
       table->columns[3].type == AIGEN_RAW_DEC2)) {
    return parse_fixed4(table, start, end, path, header_offset,
                        table->columns[3].type == AIGEN_RAW_DATE, error,
                        error_capacity);
  }

  const char *cursor = start;
  uint64_t row = 0;
  while (cursor < end) {
    if (row == table->capacity &&
        !grow_columns(table, path, error, error_capacity))
      return 0;
    uint64_t line = row + 1 + header_offset;
    for (size_t column = 0; column < table->column_count; ++column) {
      int last = column + 1 == table->column_count;
      const char *p = cursor;
      void *target = table->values[column];
      aigen_raw_type type = table->columns[column].type;
      if (type == AIGEN_RAW_STR) {
        const char *field_start = p;
        while (p < end && *p != '\t' && *p != '\n' && *p != '\r')
          ++p;
        ((const char **)target)[row] = field_start;
        char separator = p < end ? *p : '\0';
        if (last) {
          if (p == end) {
            size_t length = (size_t)(p - field_start);
            char *copy = malloc(length + 1u);
            if (!copy) {
              set_error(error, error_capacity, "raw source: allocation failed");
              return 0;
            }
            memcpy(copy, field_start, length);
            copy[length] = '\0';
            ((const char **)target)[row] = copy;
            table->tail = copy;
            cursor = p;
          } else if (separator == '\n') {
            *(char *)p = '\0';
            cursor = p + 1;
          } else if (separator == '\r') {
            *(char *)p = '\0';
            if (p + 1 == end) {
              cursor = p + 1;
            } else if (p[1] == '\n') {
              cursor = p + 2;
            } else {
              set_shape_error(error, error_capacity, path, line);
              return 0;
            }
          } else {
            set_shape_error(error, error_capacity, path, line);
            return 0;
          }
        } else if (p < end && separator == '\t') {
          *(char *)p = '\0';
          cursor = p + 1;
        } else {
          set_shape_error(error, error_capacity, path, line);
          return 0;
        }
        continue;
      }

      int ok = 0;
      const char *kind = "numeric";
      const char *next = NULL;
      switch (type) {
      case AIGEN_RAW_I32: {
        int32_t value = 0;
        next = parse_i32(p, end, &value);
        if (next) {
          ((int32_t *)target)[row] = value;
          ok = 1;
        }
        kind = "i32";
        break;
      }
      case AIGEN_RAW_I64: {
        int64_t value = 0;
        next = parse_i64(p, end, &value);
        if (next) {
          ((int64_t *)target)[row] = value;
          ok = 1;
        }
        break;
      }
      case AIGEN_RAW_DEC2: {
        int64_t value = 0;
        next = parse_dec2(p, end, &value);
        if (next) {
          ((int64_t *)target)[row] = value;
          ok = 1;
        }
        break;
      }
      case AIGEN_RAW_DATE: {
        int32_t value = 0;
        next = parse_date(p, end, &value);
        if (next) {
          ((int32_t *)target)[row] = value;
          ok = 1;
        }
        kind = "date";
        break;
      }
      case AIGEN_RAW_F64: {
        double value = 0;
        next = parse_f64(p, end, &value);
        if (next) {
          ((double *)target)[row] = value;
          ok = 1;
        }
        kind = "f64";
        break;
      }
      case AIGEN_RAW_STR:
        break;
      }
      if (!ok) {
        set_field_error(error, error_capacity, path, line,
                        table->columns[column].name, kind);
        return 0;
      }
      p = next;
      if (last) {
        if (p == end) {
          cursor = p;
        } else if (*p == '\n') {
          cursor = p + 1;
        } else if (*p == '\r' && (p + 1 == end || p[1] == '\n')) {
          cursor = p + 1 == end ? p + 1 : p + 2;
        } else {
          set_shape_error(error, error_capacity, path, line);
          return 0;
        }
      } else if (p < end && *p == '\t') {
        cursor = p + 1;
      } else {
        set_shape_error(error, error_capacity, path, line);
        return 0;
      }
    }
    ++row;
    table->rows = row;
  }
  return 1;
}

int aigen_raw_open(const char *path, const aigen_raw_column *columns,
                   size_t column_count, aigen_raw_table **out, char *error,
                   size_t error_capacity) {
  if (out)
    *out = NULL;
  if (!path || !columns || !column_count || !out) {
    set_error(error, error_capacity, "raw source: invalid arguments");
    return 0;
  }
  int descriptor = open(path, O_RDONLY);
  if (descriptor < 0) {
    if (error && error_capacity)
      snprintf(error, error_capacity, "raw source: cannot open %s: %s", path,
               strerror(errno));
    return 0;
  }
  struct stat status;
  uint64_t bytes = 0;
  if (fstat(descriptor, &status) == 0 && status.st_size > 0)
    bytes = (uint64_t)status.st_size;
  if (bytes > (uint64_t)SIZE_MAX) {
    close(descriptor);
    set_error(error, error_capacity, "raw source: file too large");
    return 0;
  }
  size_t size = (size_t)bytes;
  int has_string = 0;
  for (size_t index = 0; index < column_count; ++index)
    if (columns[index].type == AIGEN_RAW_STR) {
      has_string = 1;
      break;
    }
  char *data = NULL;
  if (size) {
    void *mapped = mmap(NULL, size,
                        has_string ? (PROT_READ | PROT_WRITE) : PROT_READ,
                        MAP_PRIVATE, descriptor, 0);
    if (mapped == MAP_FAILED) {
      if (error && error_capacity)
        snprintf(error, error_capacity, "raw source: cannot map %s: %s", path,
                 strerror(errno));
      close(descriptor);
      return 0;
    }
    data = mapped;
  }
  close(descriptor);

  aigen_raw_table *table = calloc(1, sizeof(*table));
  if (!table) {
    if (data)
      munmap(data, size);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  table->columns = calloc(column_count, sizeof(*table->columns));
  table->values = calloc(column_count, sizeof(*table->values));
  if (!table->columns || !table->values) {
    table->data = data;
    table->data_size = size;
    aigen_raw_close(table);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  table->column_count = column_count;
  for (size_t index = 0; index < column_count; ++index)
    table->columns[index] = columns[index];
  table->data = data;
  table->data_size = size;
  table->bytes = bytes;
  if (!parse_table(table, data, size, path, error, error_capacity)) {
    aigen_raw_close(table);
    return 0;
  }
  *out = table;
  return 1;
}

void aigen_raw_close(aigen_raw_table *table) {
  if (!table)
    return;
  for (size_t column = 0; column < table->column_count; ++column)
    free(table->values[column]);
  free(table->values);
  free(table->columns);
  if (table->data)
    munmap(table->data, table->data_size);
  free(table->tail);
  free(table);
}

uint64_t aigen_raw_rows(const aigen_raw_table *table) {
  return table ? table->rows : 0;
}

uint64_t aigen_raw_bytes(const aigen_raw_table *table) {
  return table ? table->bytes : 0;
}

const int32_t *aigen_raw_i32(const aigen_raw_table *table, size_t column) {
  return table && column < table->column_count &&
                 table->columns[column].type == AIGEN_RAW_I32
             ? table->values[column]
             : NULL;
}

const int32_t *aigen_raw_date(const aigen_raw_table *table, size_t column) {
  return table && column < table->column_count &&
                 table->columns[column].type == AIGEN_RAW_DATE
             ? table->values[column]
             : NULL;
}

const int64_t *aigen_raw_i64(const aigen_raw_table *table, size_t column) {
  return table && column < table->column_count &&
                 table->columns[column].type == AIGEN_RAW_I64
             ? table->values[column]
             : NULL;
}

const int64_t *aigen_raw_dec2(const aigen_raw_table *table, size_t column) {
  return table && column < table->column_count &&
                 table->columns[column].type == AIGEN_RAW_DEC2
             ? table->values[column]
             : NULL;
}

const double *aigen_raw_f64(const aigen_raw_table *table, size_t column) {
  return table && column < table->column_count &&
                 table->columns[column].type == AIGEN_RAW_F64
             ? table->values[column]
             : NULL;
}

const char *const *aigen_raw_str(const aigen_raw_table *table,
                                 size_t column) {
  return table && column < table->column_count &&
                 table->columns[column].type == AIGEN_RAW_STR
             ? (const char *const *)table->values[column]
             : NULL;
}
