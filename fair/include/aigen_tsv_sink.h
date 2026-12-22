#ifndef AIGEN_TSV_SINK_H
#define AIGEN_TSV_SINK_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  FILE *file;
  uint64_t rows;
  int field_index;
  int failed;
  uint64_t bytes;
} aigen_tsv_sink;

int aigen_tsv_sink_open(aigen_tsv_sink *sink, const char *path, char *error,
                        size_t capacity);
int aigen_tsv_sink_str(aigen_tsv_sink *sink, const char *value);
int aigen_tsv_sink_i64(aigen_tsv_sink *sink, int64_t value);
int aigen_tsv_sink_dec2(aigen_tsv_sink *sink, int64_t cents);
int aigen_tsv_sink_end_row(aigen_tsv_sink *sink);
int aigen_tsv_sink_close(aigen_tsv_sink *sink, char *error, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif
