#define _POSIX_C_SOURCE 200809L
#include "aigen_tsv_sink.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static void sink_error(char *error, size_t capacity, const char *message) {
  if (error && capacity)
    snprintf(error, capacity, "%s", message);
}

int aigen_tsv_sink_open(aigen_tsv_sink *sink, const char *path, char *error,
                        size_t capacity) {
  if (!sink || !path) {
    sink_error(error, capacity, "tsv sink: invalid arguments");
    return 0;
  }
  memset(sink, 0, sizeof(*sink));
  sink->file = fopen(path, "wb");
  if (!sink->file) {
    if (error && capacity)
      snprintf(error, capacity, "tsv sink: cannot open %s: %s", path,
               strerror(errno));
    return 0;
  }
  return 1;
}

static int sink_separator(aigen_tsv_sink *sink) {
  if (!sink || !sink->file || sink->failed)
    return 0;
  if (sink->field_index > 0) {
    if (fputc('\t', sink->file) == EOF)
      sink->failed = 1;
    else
      sink->bytes++;
  }
  sink->field_index++;
  return !sink->failed;
}

int aigen_tsv_sink_str(aigen_tsv_sink *sink, const char *value) {
  if (!sink_separator(sink) || !value)
    return 0;
  size_t length = strlen(value);
  if (fwrite(value, 1, length, sink->file) != length) {
    sink->failed = 1;
    return 0;
  }
  sink->bytes += length;
  return 1;
}

int aigen_tsv_sink_i64(aigen_tsv_sink *sink, int64_t value) {
  if (!sink_separator(sink))
    return 0;
  int written = fprintf(sink->file, "%" PRId64, value);
  if (written < 0) {
    sink->failed = 1;
    return 0;
  }
  sink->bytes += (uint64_t)written;
  return 1;
}

int aigen_tsv_sink_dec2(aigen_tsv_sink *sink, int64_t cents) {
  if (!sink_separator(sink))
    return 0;
  int negative = cents < 0;
  uint64_t magnitude = negative ? (uint64_t)(-(cents + 1)) + 1u
                                : (uint64_t)cents;
  uint64_t whole = magnitude / 100u;
  unsigned fraction = (unsigned)(magnitude % 100u);
  int written = fprintf(sink->file, "%s%" PRIu64 ".%02u",
                        negative ? "-" : "", whole, fraction);
  if (written < 0) {
    sink->failed = 1;
    return 0;
  }
  sink->bytes += (uint64_t)written;
  return 1;
}

int aigen_tsv_sink_end_row(aigen_tsv_sink *sink) {
  if (!sink || !sink->file || sink->failed || sink->field_index == 0)
    return 0;
  if (fputc('\n', sink->file) == EOF) {
    sink->failed = 1;
    return 0;
  }
  sink->bytes++;
  sink->field_index = 0;
  sink->rows++;
  return 1;
}

int aigen_tsv_sink_close(aigen_tsv_sink *sink, char *error, size_t capacity) {
  if (!sink || !sink->file) {
    sink_error(error, capacity, "tsv sink: not open");
    return 0;
  }
  int ok = !sink->failed;
  if (fflush(sink->file) != 0)
    ok = 0;
  if (fclose(sink->file) != 0)
    ok = 0;
  sink->file = NULL;
  if (!ok)
    sink_error(error, capacity, "tsv sink: write failed");
  return ok;
}
