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

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

#define AIGEN_RAW_FIELD_LIMIT 64u
#define AIGEN_RAW_HUGEPAGE_BYTES (2u << 20)
#ifndef MADV_HUGEPAGE
#define MADV_HUGEPAGE 14
#endif
#if defined(__GNUC__) || defined(__clang__)
#define RAW_ALWAYS_INLINE __attribute__((always_inline)) inline
#else
#define RAW_ALWAYS_INLINE inline
#endif

struct aigen_raw_table {
  aigen_raw_column *columns;
  size_t column_count;
  uint64_t rows;
  uint64_t capacity;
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

static RAW_ALWAYS_INLINE int days_from_civil(int year, unsigned month,
                                             unsigned day) {
  static const unsigned short month_start[12] = {
      306, 337, 0,  31,  61,  92,
      122, 153, 184, 214, 245, 275};
  int adjusted = year - (month <= 2 ? 1 : 0);
  int base = 0;
  unsigned yoe;
  if (adjusted >= 0) {
    yoe = (unsigned)adjusted;
  } else {
    yoe = 399u;
    base = -146097;
  }
  unsigned century = (unsigned)(((uint64_t)yoe * 42949673ull) >> 32);
  unsigned eras = (unsigned)(((uint64_t)yoe * 10737419ull) >> 32);
  unsigned doy = (unsigned)month_start[month - 1u] + day - 1u;
  unsigned doe = yoe * 365u + (yoe >> 2) - century + eras + doy;
  return base + (int)doe - 719468;
}

static RAW_ALWAYS_INLINE uint32_t raw_load_le32(const char *p) {
  return (uint32_t)(unsigned char)p[0] |
         ((uint32_t)(unsigned char)p[1] << 8) |
         ((uint32_t)(unsigned char)p[2] << 16) |
         ((uint32_t)(unsigned char)p[3] << 24);
}

static RAW_ALWAYS_INLINE uint32_t raw_load_le16(const char *p) {
  return (uint32_t)(unsigned char)p[0] |
         ((uint32_t)(unsigned char)p[1] << 8);
}

static RAW_ALWAYS_INLINE int raw_digits4(uint32_t word) {
  return (word & 0xF0F0F0F0u) == 0x30303030u &&
         ((word + 0x06060606u) & 0xF0F0F0F0u) == 0x30303030u;
}

static RAW_ALWAYS_INLINE int raw_digits2(uint32_t word) {
  return (word & 0xF0F0u) == 0x3030u &&
         ((word + 0x0606u) & 0xF0F0u) == 0x3030u;
}

static RAW_ALWAYS_INLINE uint32_t raw_value4(uint32_t word) {
  return (word & 0xFu) * 1000u + ((word >> 8) & 0xFu) * 100u +
         ((word >> 16) & 0xFu) * 10u + ((word >> 24) & 0xFu);
}

static RAW_ALWAYS_INLINE uint32_t raw_value2(uint32_t word) {
  return (word & 0xFu) * 10u + ((word >> 8) & 0xFu);
}

static RAW_ALWAYS_INLINE int raw_parse_unsigned(const char *p,
                                                const char *limit,
                                                uint64_t *out) {
  size_t length = (size_t)(limit - p);
  uint64_t value = 0;
  size_t index = 0;
  while (index + 4u <= length) {
    uint32_t word = raw_load_le32(p + index);
    if (!raw_digits4(word))
      return 0;
    value = value * 10000u + raw_value4(word);
    index += 4u;
  }
  while (index < length) {
    unsigned digit = (unsigned char)p[index] - '0';
    if (digit > 9u)
      return 0;
    value = value * 10u + digit;
    index++;
  }
  *out = value;
  return 1;
}

static RAW_ALWAYS_INLINE int parse_i32_field(const char **cursor,
                                             const char *limit, int32_t *out) {
  const char *p = *cursor;
  if (p == limit)
    return 0;
  size_t length = (size_t)(limit - p);
  if (length <= 9u) {
    uint64_t value = 0;
    if (raw_parse_unsigned(p, limit, &value) && value <= (uint64_t)INT32_MAX) {
      *out = (int32_t)value;
      *cursor = limit;
      return 1;
    }
  }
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

static RAW_ALWAYS_INLINE int parse_i64_field(const char **cursor,
                                             const char *limit, int64_t *out) {
  const char *p = *cursor;
  if (p == limit)
    return 0;
  size_t length = (size_t)(limit - p);
  if (length <= 18u) {
    uint64_t value = 0;
    if (raw_parse_unsigned(p, limit, &value)) {
      *out = (int64_t)value;
      *cursor = limit;
      return 1;
    }
  }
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

static RAW_ALWAYS_INLINE int parse_dec2_field(const char **cursor,
                                              const char *limit,
                                              int64_t *out) {
  const char *p = *cursor;
  if (p == limit)
    return 0;
  size_t length = (size_t)(limit - p);
  if (length >= 4u && length <= 21u && p[length - 3u] == '.' &&
      (unsigned char)p[0] >= '0' && (unsigned char)p[0] <= '9') {
    uint32_t fraction_word = raw_load_le16(limit - 2);
    if (raw_digits2(fraction_word)) {
      uint64_t whole = 0;
      if (!raw_parse_unsigned(p, limit - 3, &whole))
        return 0;
      static const uint64_t max_whole = 92233720368547758ull;
      if (whole > max_whole)
        return 0;
      uint64_t fraction = raw_value2(fraction_word);
      if (whole == max_whole && fraction > 7u)
        return 0;
      *out = (int64_t)(whole * 100u + fraction);
      *cursor = limit;
      return 1;
    }
  }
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

static RAW_ALWAYS_INLINE int parse_date_field(const char **cursor,
                                              const char *limit,
                                              int32_t *out) {
  const char *p = *cursor;
  if ((size_t)(limit - p) < 10u || p[4] != '-' || p[7] != '-')
    return 0;
  uint32_t year_word = raw_load_le32(p);
  uint32_t month_word = raw_load_le16(p + 5);
  uint32_t day_word = raw_load_le16(p + 8);
  if (!raw_digits4(year_word) || !raw_digits2(month_word) ||
      !raw_digits2(day_word))
    return 0;
  unsigned year = raw_value4(year_word);
  unsigned month = raw_value2(month_word);
  unsigned day = raw_value2(day_word);
  if (month < 1u || month > 12u || day < 1u || day > 31u)
    return 0;
  *out = days_from_civil((int)year, month, day);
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

typedef struct {
  aigen_raw_table *table;
  const char *path;
  char *error;
  size_t error_capacity;
  uint32_t field_count;
  uint32_t field;
  uint64_t line;
  const char *field_start;
  int32_t field_column[AIGEN_RAW_FIELD_LIMIT];
  aigen_raw_type field_type[AIGEN_RAW_FIELD_LIMIT];
  void *field_target[AIGEN_RAW_FIELD_LIMIT];
} RawParser;

static int raw_field_error(RawParser *parser, uint32_t field,
                           const char *expected) {
  int32_t column = parser->field_column[field];
  if (parser->error && parser->error_capacity && column >= 0)
    snprintf(parser->error, parser->error_capacity,
             "raw source: %s line %llu column %s is not %s", parser->path,
             (unsigned long long)(parser->line + 1),
             parser->table->columns[column].name, expected);
  return 0;
}

static RAW_ALWAYS_INLINE int raw_store_field(RawParser *parser,
                                             const char *start, const char *end,
                                             int strip_cr) {
  if (strip_cr && end > start && end[-1] == '\r')
    end--;
  int32_t column = parser->field_column[parser->field];
  if (column < 0)
    return 1;
  aigen_raw_type type = parser->field_type[parser->field];
  void *target = parser->field_target[parser->field];
  uint64_t row = parser->line;
  const char *cursor = start;
  switch (type) {
  case AIGEN_RAW_STR: {
    aigen_raw_slice *slices = target;
    slices[row].offset = (uint32_t)(start - parser->table->base);
    slices[row].length = (uint32_t)(end - start);
    return 1;
  }
  case AIGEN_RAW_DEC2: {
    int64_t value = 0;
    if (!parse_dec2_field(&cursor, end, &value) || cursor != end)
      return raw_field_error(parser, parser->field, "numeric");
    ((int64_t *)target)[row] = value;
    return 1;
  }
  case AIGEN_RAW_I32: {
    int32_t value = 0;
    if (!parse_i32_field(&cursor, end, &value) || cursor != end)
      return raw_field_error(parser, parser->field, "i32");
    ((int32_t *)target)[row] = value;
    return 1;
  }
  case AIGEN_RAW_DATE: {
    int32_t value = 0;
    if (!parse_date_field(&cursor, end, &value) || cursor != end)
      return raw_field_error(parser, parser->field, "date");
    ((int32_t *)target)[row] = value;
    return 1;
  }
  case AIGEN_RAW_I64: {
    int64_t value = 0;
    if (!parse_i64_field(&cursor, end, &value) || cursor != end)
      return raw_field_error(parser, parser->field, "numeric");
    ((int64_t *)target)[row] = value;
    return 1;
  }
  case AIGEN_RAW_F64: {
    double value = 0.0;
    if (!parse_f64(start, end, &value))
      return raw_field_error(parser, parser->field, "f64");
    ((double *)target)[row] = value;
    return 1;
  }
  }
  return 0;
}

static inline uint32_t delimiter_mask16(const unsigned char *data) {
#if defined(__SSE2__)
  __m128i bytes = _mm_loadu_si128((const __m128i *)data);
  __m128i tabs = _mm_cmpeq_epi8(bytes, _mm_set1_epi8('\t'));
  __m128i lines = _mm_cmpeq_epi8(bytes, _mm_set1_epi8('\n'));
  return (uint32_t)_mm_movemask_epi8(_mm_or_si128(tabs, lines));
#else
  uint32_t mask = 0;
  for (unsigned index = 0; index < 16u; ++index) {
    unsigned char value = data[index];
    if (value == '\t' || value == '\n')
      mask |= 1u << index;
  }
  return mask;
#endif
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

  uint64_t capacity = bytes ? bytes / field_count + 1u : 0;
  table->capacity = capacity;
  if (capacity > 0) {
    for (size_t column = 0; column < column_count; ++column) {
      size_t width = type_width(table->columns[column].type);
      if (row_count_overflows(capacity, width)) {
        set_error(error, error_capacity, "raw source: table too large");
        goto fail;
      }
      size_t needed = (size_t)(capacity * width);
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
  if (bytes == 0) {
    *out = table;
    return 1;
  }

  RawParser parser;
  memset(&parser, 0, sizeof(parser));
  parser.table = table;
  parser.path = path;
  parser.error = error;
  parser.error_capacity = error_capacity;
  parser.field_count = field_count;
  parser.field_start = (const char *)data;
  for (uint32_t field = 0; field < field_count; ++field) {
    int32_t column = field_map[field];
    parser.field_column[field] = column;
    if (column >= 0) {
      parser.field_type[field] = table->columns[column].type;
      parser.field_target[field] = table->values[column];
    } else {
      parser.field_type[field] = AIGEN_RAW_STR;
      parser.field_target[field] = NULL;
    }
  }

#define RAW_PARSE_DELIMITER(position, delimiter)                               \
  do {                                                                         \
    const char *field_end = (const char *)data + (position);                   \
    if (parser.field + 1u < parser.field_count) {                              \
      if ((delimiter) != '\t')                                                 \
        goto field_count_error;                                                \
      if (!raw_store_field(&parser, parser.field_start, field_end, 0))         \
        goto fail;                                                             \
      parser.field++;                                                          \
    } else {                                                                   \
      if ((delimiter) != '\n')                                                 \
        goto field_count_error;                                                \
      if (!raw_store_field(&parser, parser.field_start, field_end, 1))         \
        goto fail;                                                             \
      parser.field = 0;                                                        \
      parser.line++;                                                           \
    }                                                                          \
    parser.field_start = field_end + 1;                                        \
  } while (0)

  size_t position = 0;
  size_t length = (size_t)bytes;
  while (position + 64u <= length) {
    uint64_t mask =
        (uint64_t)delimiter_mask16(data + position) |
        ((uint64_t)delimiter_mask16(data + position + 16u) << 16) |
        ((uint64_t)delimiter_mask16(data + position + 32u) << 32) |
        ((uint64_t)delimiter_mask16(data + position + 48u) << 48);
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctzll(mask);
      RAW_PARSE_DELIMITER(position + bit, data[position + bit]);
      mask &= mask - 1u;
    }
    position += 64u;
  }
  while (position + 16u <= length) {
    uint32_t mask = delimiter_mask16(data + position);
    while (mask) {
      unsigned bit = (unsigned)__builtin_ctz(mask);
      RAW_PARSE_DELIMITER(position + bit, data[position + bit]);
      mask &= mask - 1u;
    }
    position += 16u;
  }
  while (position < length) {
    unsigned char delimiter = data[position];
    if (delimiter == '\t' || delimiter == '\n')
      RAW_PARSE_DELIMITER(position, delimiter);
    position++;
  }
  const char *limit = (const char *)data + bytes;
  if (parser.field > 0 || parser.field_start < limit) {
    if (parser.field + 1u != field_count)
      goto field_count_error;
    if (!raw_store_field(&parser, parser.field_start, limit, 1))
      goto fail;
    parser.line++;
  }
#undef RAW_PARSE_DELIMITER
  table->rows = parser.line;
  *out = table;
  return 1;

field_count_error:
  if (error && error_capacity)
    snprintf(error, error_capacity,
             "raw source: %s line %llu has wrong field count", path,
             (unsigned long long)(parser.line + 1));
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
        (void)munmap(table->values[column],
                     (size_t)(table->capacity * width));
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
