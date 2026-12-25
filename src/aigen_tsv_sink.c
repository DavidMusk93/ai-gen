#define _POSIX_C_SOURCE 200809L
#include "aigen_tsv_sink.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define AIGEN_TSV_SINK_BUFFER (1u << 20)

static void sink_error(char *error, size_t capacity, const char *message) {
  if (error && capacity)
    snprintf(error, capacity, "%s", message);
}

static int flush_buffer(aigen_tsv_sink *sink) {
  size_t offset = 0;
  while (offset < sink->used) {
    ssize_t written =
        write(sink->fd, sink->buffer + offset, sink->used - offset);
    if (written < 0) {
      if (errno == EINTR)
        continue;
      sink->failed = 1;
      return 0;
    }
    offset += (size_t)written;
  }
  sink->used = 0;
  return 1;
}

static const char sink_digits[200] =
    "0001020304050607080910111213141516171819"
    "2021222324252627282930313233343536373839"
    "4041424344454647484950515253545556575859"
    "6061626364656667686970717273747576777879"
    "8081828384858687888990919293949596979899";

static char *sink_format_u64_backward(uint64_t magnitude, char *end) {
  while (magnitude >= 100u) {
    unsigned pair = (unsigned)(magnitude % 100u);
    magnitude /= 100u;
    end -= 2;
    end[0] = sink_digits[pair * 2u];
    end[1] = sink_digits[pair * 2u + 1u];
  }
  if (magnitude >= 10u) {
    unsigned pair = (unsigned)magnitude;
    end -= 2;
    end[0] = sink_digits[pair * 2u];
    end[1] = sink_digits[pair * 2u + 1u];
  } else {
    end -= 1;
    end[0] = (char)('0' + magnitude);
  }
  return end;
}

static int sink_write_field(aigen_tsv_sink *sink, const void *data,
                            size_t length) {
  if (!sink || sink->fd < 0 || sink->failed)
    return 0;
  size_t prefix = sink->field_index > 0 ? 1u : 0u;
  if (length > sink->capacity - prefix) {
    sink->failed = 1;
    return 0;
  }
  size_t need = prefix + length;
  if (sink->used + need > sink->capacity && !flush_buffer(sink))
    return 0;
  unsigned char *target = sink->buffer + sink->used;
  if (prefix)
    *target++ = '\t';
  if (length)
    memcpy(target, data, length);
  sink->field_index++;
  sink->used += need;
  sink->bytes += need;
  return 1;
}

int aigen_tsv_sink_open(aigen_tsv_sink *sink, const char *path, char *error,
                        size_t capacity) {
  if (!sink || !path) {
    sink_error(error, capacity, "tsv sink: invalid arguments");
    return 0;
  }
  memset(sink, 0, sizeof(*sink));
  sink->fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0666);
  if (sink->fd < 0) {
    if (error && capacity)
      snprintf(error, capacity, "tsv sink: cannot open %s: %s", path,
               strerror(errno));
    return 0;
  }
  sink->buffer = malloc(AIGEN_TSV_SINK_BUFFER);
  if (!sink->buffer) {
    close(sink->fd);
    sink->fd = -1;
    sink_error(error, capacity, "tsv sink: allocation failed");
    return 0;
  }
  sink->capacity = AIGEN_TSV_SINK_BUFFER;
  return 1;
}

int aigen_tsv_sink_str(aigen_tsv_sink *sink, const char *value,
                       size_t length) {
  if (!value)
    return 0;
  return sink_write_field(sink, value, length);
}

int aigen_tsv_sink_i32(aigen_tsv_sink *sink, int32_t value) {
  return aigen_tsv_sink_i64(sink, (int64_t)value);
}

int aigen_tsv_sink_i64(aigen_tsv_sink *sink, int64_t value) {
  char buffer[32];
  char *end = buffer + sizeof buffer;
  int negative = value < 0;
  uint64_t magnitude =
      negative ? (uint64_t)(-(value + 1)) + 1u : (uint64_t)value;
  char *start = sink_format_u64_backward(magnitude, end);
  if (negative)
    *--start = '-';
  return sink_write_field(sink, start, (size_t)(end - start));
}

static int sink_dec_scaled(aigen_tsv_sink *sink, int64_t value,
                           unsigned scale) {
  static const uint64_t powers[7] = {1, 10, 100, 1000, 10000, 100000, 1000000};
  if (scale < 2u || scale > 6u || (scale & 1u) != 0u)
    return 0;
  int negative = value < 0;
  uint64_t magnitude =
      negative ? (uint64_t)(-(value + 1)) + 1u : (uint64_t)value;
  uint64_t divisor = powers[scale];
  uint64_t whole = magnitude / divisor;
  uint64_t fraction = magnitude % divisor;
  char whole_buffer[24];
  char *whole_end = whole_buffer + sizeof whole_buffer;
  char *whole_start = sink_format_u64_backward(whole, whole_end);
  if (negative)
    *--whole_start = '-';
  char fraction_digits[8];
  char *fraction_cursor = fraction_digits + scale;
  for (unsigned pair = 0; pair < scale / 2u; ++pair) {
    unsigned value_pair = (unsigned)(fraction % 100u);
    fraction /= 100u;
    fraction_cursor -= 2;
    fraction_cursor[0] = sink_digits[value_pair * 2u];
    fraction_cursor[1] = sink_digits[value_pair * 2u + 1u];
  }
  char field[48];
  size_t whole_length = (size_t)(whole_end - whole_start);
  memcpy(field, whole_start, whole_length);
  field[whole_length] = '.';
  memcpy(field + whole_length + 1u, fraction_digits, scale);
  return sink_write_field(sink, field, whole_length + 1u + scale);
}

int aigen_tsv_sink_dec2(aigen_tsv_sink *sink, int64_t cents) {
  return sink_dec_scaled(sink, cents, 2u);
}

int aigen_tsv_sink_dec4(aigen_tsv_sink *sink, int64_t atoms) {
  return sink_dec_scaled(sink, atoms, 4u);
}

int aigen_tsv_sink_dec6(aigen_tsv_sink *sink, int64_t atoms) {
  return sink_dec_scaled(sink, atoms, 6u);
}

static void civil_from_days(int32_t days, int *year, unsigned *month,
                            unsigned *day) {
  int32_t z = days + 719468;
  int era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);
  unsigned yoe =
      (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
  int y = (int)yoe + era * 400;
  unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
  unsigned mp = (5u * doy + 2u) / 153u;
  unsigned d = doy - (153u * mp + 2u) / 5u + 1u;
  unsigned m = mp < 10u ? mp + 3u : mp - 9u;
  *year = y + (m <= 2u);
  *month = m;
  *day = d;
}

int aigen_tsv_sink_date(aigen_tsv_sink *sink, int32_t days) {
  int year = 0;
  unsigned month = 0, day = 0;
  civil_from_days(days, &year, &month, &day);
  char field[10];
  int magnitude = year < 0 ? -year : year;
  field[0] = (char)('0' + (magnitude / 1000) % 10);
  field[1] = (char)('0' + (magnitude / 100) % 10);
  field[2] = (char)('0' + (magnitude / 10) % 10);
  field[3] = (char)('0' + magnitude % 10);
  field[4] = '-';
  field[5] = (char)('0' + month / 10u);
  field[6] = (char)('0' + month % 10u);
  field[7] = '-';
  field[8] = (char)('0' + day / 10u);
  field[9] = (char)('0' + day % 10u);
  return sink_write_field(sink, field, sizeof field);
}

int aigen_tsv_sink_f64(aigen_tsv_sink *sink, double value) {
  char text[64];
  int written = snprintf(text, sizeof text, "%.17g", value);
  if (written <= 0 || (size_t)written >= sizeof text)
    return 0;
  return aigen_tsv_sink_str(sink, text, (size_t)written);
}

int aigen_tsv_sink_end_row(aigen_tsv_sink *sink) {
  if (!sink || sink->fd < 0 || sink->failed || sink->field_index == 0)
    return 0;
  if (sink->used + 1u > sink->capacity && !flush_buffer(sink))
    return 0;
  sink->buffer[sink->used++] = '\n';
  sink->bytes++;
  sink->field_index = 0;
  sink->rows++;
  return 1;
}

int aigen_tsv_sink_close(aigen_tsv_sink *sink, char *error, size_t capacity) {
  if (!sink || sink->fd < 0) {
    sink_error(error, capacity, "tsv sink: not open");
    return 0;
  }
  int ok = !sink->failed;
  if (ok && !flush_buffer(sink))
    ok = 0;
  if (close(sink->fd) != 0)
    ok = 0;
  sink->fd = -1;
  free(sink->buffer);
  sink->buffer = NULL;
  sink->capacity = 0;
  sink->used = 0;
  if (!ok)
    sink_error(error, capacity, "tsv sink: write failed");
  return ok;
}
