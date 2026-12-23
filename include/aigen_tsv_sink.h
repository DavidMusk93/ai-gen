/* Root-native streaming TSV sink: buffered writes, exact typed formatting and
 * no per-value stdio call. */
#ifndef AIGEN_TSV_SINK_H
#define AIGEN_TSV_SINK_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
  int fd;
  unsigned char *buffer;
  size_t capacity;
  size_t used;
  uint64_t rows;
  uint64_t bytes;
  int field_index;
  int failed;
} aigen_tsv_sink;

int aigen_tsv_sink_open(aigen_tsv_sink *sink, const char *path, char *error,
                        size_t capacity);
int aigen_tsv_sink_str(aigen_tsv_sink *sink, const char *value,
                       size_t length);
int aigen_tsv_sink_i32(aigen_tsv_sink *sink, int32_t value);
int aigen_tsv_sink_i64(aigen_tsv_sink *sink, int64_t value);
int aigen_tsv_sink_dec2(aigen_tsv_sink *sink, int64_t cents);
int aigen_tsv_sink_dec4(aigen_tsv_sink *sink, int64_t atoms);
int aigen_tsv_sink_dec6(aigen_tsv_sink *sink, int64_t atoms);
int aigen_tsv_sink_date(aigen_tsv_sink *sink, int32_t days);
int aigen_tsv_sink_f64(aigen_tsv_sink *sink, double value);
int aigen_tsv_sink_end_row(aigen_tsv_sink *sink);
int aigen_tsv_sink_close(aigen_tsv_sink *sink, char *error, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif
