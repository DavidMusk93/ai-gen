#define _POSIX_C_SOURCE 200809L
#include "aigen_raw_source.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct aigen_raw_table {
  aigen_raw_column *columns;
  size_t column_count;
  uint64_t rows;
  uint64_t capacity;
  void **values;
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

static int parse_date(const char *text, int32_t *out) {
  if (strlen(text) != 10 || text[4] != '-' || text[7] != '-')
    return 0;
  int values[3] = {0, 0, 0};
  const int starts[3] = {0, 5, 8};
  const int lengths[3] = {4, 2, 2};
  for (int part = 0; part < 3; ++part) {
    for (int i = 0; i < lengths[part]; ++i) {
      char ch = text[starts[part] + i];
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

static int parse_dec2(const char *text, int64_t *out) {
  const char *cursor = text;
  int negative = 0;
  if (*cursor == '-') {
    negative = 1;
    cursor++;
  } else if (*cursor == '+') {
    cursor++;
  }
  if (*cursor == '\0')
    return 0;
  int64_t whole = 0;
  int whole_digits = 0;
  while (*cursor >= '0' && *cursor <= '9') {
    int digit = *cursor - '0';
    if (whole > (INT64_MAX - digit) / 10)
      return 0;
    whole = whole * 10 + digit;
    whole_digits++;
    cursor++;
  }
  if (!whole_digits)
    return 0;
  int64_t fraction = 0;
  int fraction_digits = 0;
  if (*cursor == '.') {
    cursor++;
    while (*cursor >= '0' && *cursor <= '9') {
      if (fraction_digits >= 2)
        return 0;
      fraction = fraction * 10 + (*cursor - '0');
      fraction_digits++;
      cursor++;
    }
    if (!fraction_digits)
      return 0;
  }
  if (*cursor != '\0')
    return 0;
  while (fraction_digits < 2) {
    fraction *= 10;
    fraction_digits++;
  }
  if (whole > (INT64_MAX - fraction) / 100)
    return 0;
  int64_t cents = whole * 100 + fraction;
  *out = negative ? -cents : cents;
  return 1;
}

static int ensure_capacity(aigen_raw_table *table, uint64_t capacity,
                           char *error, size_t error_capacity) {
  if (capacity <= table->capacity)
    return 1;
  for (size_t column = 0; column < table->column_count; ++column) {
    size_t width = 0;
    switch (table->columns[column].type) {
    case AIGEN_RAW_I32:
    case AIGEN_RAW_DATE:
      width = sizeof(int32_t);
      break;
    case AIGEN_RAW_I64:
    case AIGEN_RAW_DEC2:
      width = sizeof(int64_t);
      break;
    case AIGEN_RAW_F64:
      width = sizeof(double);
      break;
    case AIGEN_RAW_STR:
      width = sizeof(char *);
      break;
    }
    void *resized = realloc(table->values[column], capacity * width);
    if (!resized) {
      set_error(error, error_capacity, "raw source: allocation failed");
      return 0;
    }
    table->values[column] = resized;
  }
  table->capacity = capacity;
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
  FILE *file = fopen(path, "rb");
  if (!file) {
    if (error && error_capacity)
      snprintf(error, error_capacity, "raw source: cannot open %s: %s", path,
               strerror(errno));
    return 0;
  }
  struct stat status;
  uint64_t bytes = 0;
  if (fstat(fileno(file), &status) == 0 && status.st_size > 0)
    bytes = (uint64_t)status.st_size;
  aigen_raw_table *table = calloc(1, sizeof(*table));
  if (!table) {
    fclose(file);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  table->columns = calloc(column_count, sizeof(*table->columns));
  table->values = calloc(column_count, sizeof(*table->values));
  if (!table->columns || !table->values) {
    fclose(file);
    aigen_raw_close(table);
    set_error(error, error_capacity, "raw source: allocation failed");
    return 0;
  }
  table->column_count = column_count;
  for (size_t index = 0; index < column_count; ++index)
    table->columns[index] = columns[index];
  table->bytes = bytes;
  if (!ensure_capacity(table, 1024, error, error_capacity)) {
    fclose(file);
    aigen_raw_close(table);
    return 0;
  }
  char *line = NULL;
  size_t line_capacity = 0;
  ssize_t length;
  uint64_t line_number = 0;
  int ok = 1;
  while ((length = getline(&line, &line_capacity, file)) >= 0) {
    line_number++;
    while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r'))
      line[--length] = '\0';
    if (line_number == 1 && length == 0)
      continue;
    if (table->rows == table->capacity &&
        !ensure_capacity(table, table->capacity * 2, error, error_capacity)) {
      ok = 0;
      break;
    }
    const char *field = line;
    for (size_t column = 0; column < column_count; ++column) {
      const char *tab = strchr(field, '\t');
      const char *end = tab ? tab : field + strlen(field);
      if ((column + 1 < column_count && !tab) ||
          (column + 1 == column_count && tab)) {
        if (error && error_capacity)
          snprintf(error, error_capacity,
                   "raw source: %s line %llu has wrong field count",
                   path, (unsigned long long)line_number);
        ok = 0;
        break;
      }
      size_t field_length = (size_t)(end - field);
      char saved = *end;
      char *copy = malloc(field_length + 1);
      if (!copy) {
        set_error(error, error_capacity, "raw source: allocation failed");
        ok = 0;
        break;
      }
      memcpy(copy, field, field_length);
      copy[field_length] = '\0';
      void *target = table->values[column];
      uint64_t row = table->rows;
      switch (table->columns[column].type) {
      case AIGEN_RAW_I32: {
        char *parse_end = NULL;
        errno = 0;
        long value = strtol(copy, &parse_end, 10);
        if (errno || *copy == '\0' || *parse_end != '\0' ||
            value < INT32_MIN || value > INT32_MAX) {
          if (error && error_capacity)
            snprintf(error, error_capacity,
                     "raw source: %s line %llu column %s is not i32",
                     path, (unsigned long long)line_number,
                     table->columns[column].name);
          ok = 0;
        } else {
          ((int32_t *)target)[row] = (int32_t)value;
        }
        break;
      }
      case AIGEN_RAW_I64:
      case AIGEN_RAW_DEC2: {
        int64_t value = 0;
        int parsed = table->columns[column].type == AIGEN_RAW_DEC2
                         ? parse_dec2(copy, &value)
                         : 1;
        if (parsed && table->columns[column].type == AIGEN_RAW_I64) {
          char *parse_end = NULL;
          errno = 0;
          long long integer = strtoll(copy, &parse_end, 10);
          if (errno || *copy == '\0' || *parse_end != '\0')
            parsed = 0;
          value = (int64_t)integer;
        }
        if (!parsed) {
          if (error && error_capacity)
            snprintf(error, error_capacity,
                     "raw source: %s line %llu column %s is not numeric",
                     path, (unsigned long long)line_number,
                     table->columns[column].name);
          ok = 0;
        } else {
          ((int64_t *)target)[row] = value;
        }
        break;
      }
      case AIGEN_RAW_F64: {
        char *parse_end = NULL;
        errno = 0;
        double value = strtod(copy, &parse_end);
        if (errno || *copy == '\0' || *parse_end != '\0') {
          if (error && error_capacity)
            snprintf(error, error_capacity,
                     "raw source: %s line %llu column %s is not f64",
                     path, (unsigned long long)line_number,
                     table->columns[column].name);
          ok = 0;
        } else {
          ((double *)target)[row] = value;
        }
        break;
      }
      case AIGEN_RAW_DATE: {
        int32_t value = 0;
        if (!parse_date(copy, &value)) {
          if (error && error_capacity)
            snprintf(error, error_capacity,
                     "raw source: %s line %llu column %s is not date",
                     path, (unsigned long long)line_number,
                     table->columns[column].name);
          ok = 0;
        } else {
          ((int32_t *)target)[row] = value;
        }
        break;
      }
      case AIGEN_RAW_STR: {
        ((char **)target)[row] = copy;
        copy = NULL;
        break;
      }
      }
      if (copy)
        free(copy);
      *((char *)end) = saved;
      if (!ok)
        break;
      field = tab ? tab + 1 : end;
    }
    if (!ok)
      break;
    table->rows++;
  }
  free(line);
  fclose(file);
  if (!ok) {
    aigen_raw_close(table);
    return 0;
  }
  *out = table;
  return 1;
}

void aigen_raw_close(aigen_raw_table *table) {
  if (!table)
    return;
  for (size_t column = 0; column < table->column_count; ++column) {
    if (table->columns[column].type == AIGEN_RAW_STR &&
        table->values[column]) {
      char **strings = table->values[column];
      for (uint64_t row = 0; row < table->rows; ++row)
        free(strings[row]);
    }
    free(table->values[column]);
  }
  free(table->values);
  free(table->columns);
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
