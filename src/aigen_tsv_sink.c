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

static unsigned char *reserve(aigen_tsv_sink *sink, size_t length) {
  if (sink->failed || length > sink->capacity)
    return NULL;
  if (sink->used + length > sink->capacity && !flush_buffer(sink))
    return NULL;
  unsigned char *target = sink->buffer + sink->used;
  sink->used += length;
  sink->bytes += length;
  return target;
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

static int separator(aigen_tsv_sink *sink) {
  if (!sink || sink->fd < 0 || sink->failed)
    return 0;
  if (sink->field_index > 0) {
    unsigned char *target = reserve(sink, 1);
    if (!target)
      return 0;
    *target = '\t';
  }
  sink->field_index++;
  return 1;
}

int aigen_tsv_sink_str(aigen_tsv_sink *sink, const char *value,
                       size_t length) {
  if (!separator(sink) || !value)
    return 0;
  if (length == 0)
    return 1;
  if (length > sink->capacity) {
    sink->failed = 1;
    return 0;
  }
  if (sink->used + length > sink->capacity && !flush_buffer(sink))
    return 0;
  memcpy(sink->buffer + sink->used, value, length);
  sink->used += length;
  sink->bytes += length;
  return 1;
}

int aigen_tsv_sink_i32(aigen_tsv_sink *sink, int32_t value) {
  return aigen_tsv_sink_i64(sink, (int64_t)value);
}

int aigen_tsv_sink_i64(aigen_tsv_sink *sink, int64_t value) {
  char digits[32];
  size_t count = 0;
  int negative = value < 0;
  uint64_t magnitude =
      negative ? (uint64_t)(-(value + 1)) + 1u : (uint64_t)value;
  do {
    digits[count++] = (char)('0' + magnitude % 10u);
    magnitude /= 10u;
  } while (magnitude != 0);
  if (!separator(sink))
    return 0;
  size_t length = count + (negative ? 1u : 0u);
  unsigned char *target = reserve(sink, length);
  if (!target)
    return 0;
  size_t position = 0;
  if (negative)
    target[position++] = '-';
  while (count > 0)
    target[position++] = (unsigned char)digits[--count];
  return 1;
}

static int sink_dec_scaled(aigen_tsv_sink *sink, int64_t value,
                           unsigned scale) {
  static const uint64_t powers[7] = {1, 10, 100, 1000, 10000, 100000, 1000000};
  if (scale < 2u || scale > 6u || (scale & 1u) != 0u)
    return 0;
  char digits[32];
  size_t count = 0;
  int negative = value < 0;
  uint64_t magnitude =
      negative ? (uint64_t)(-(value + 1)) + 1u : (uint64_t)value;
  uint64_t divisor = powers[scale];
  uint64_t whole = magnitude / divisor;
  uint64_t fraction = magnitude % divisor;
  do {
    digits[count++] = (char)('0' + whole % 10u);
    whole /= 10u;
  } while (whole != 0);
  if (!separator(sink))
    return 0;
  size_t length = count + (negative ? 1u : 0u) + 1u + scale;
  unsigned char *target = reserve(sink, length);
  if (!target)
    return 0;
  size_t position = 0;
  if (negative)
    target[position++] = '-';
  while (count > 0)
    target[position++] = (unsigned char)digits[--count];
  target[position++] = '.';
  for (unsigned index = 0; index < scale; ++index) {
    uint64_t digit_power = powers[scale - index - 1u];
    target[position++] =
        (unsigned char)('0' + (fraction / digit_power) % 10u);
  }
  return 1;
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
  if (!separator(sink))
    return 0;
  unsigned char *target = reserve(sink, 10u);
  if (!target)
    return 0;
  int magnitude = year < 0 ? -year : year;
  target[0] = (unsigned char)('0' + (magnitude / 1000) % 10);
  target[1] = (unsigned char)('0' + (magnitude / 100) % 10);
  target[2] = (unsigned char)('0' + (magnitude / 10) % 10);
  target[3] = (unsigned char)('0' + magnitude % 10);
  target[4] = '-';
  target[5] = (unsigned char)('0' + month / 10u);
  target[6] = (unsigned char)('0' + month % 10u);
  target[7] = '-';
  target[8] = (unsigned char)('0' + day / 10u);
  target[9] = (unsigned char)('0' + day % 10u);
  return 1;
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
  unsigned char *target = reserve(sink, 1);
  if (!target)
    return 0;
  *target = '\n';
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
