#ifndef AIGEN_RAW_SOURCE_H
#define AIGEN_RAW_SOURCE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  AIGEN_RAW_I32 = 0,
  AIGEN_RAW_I64 = 1,
  AIGEN_RAW_F64 = 2,
  AIGEN_RAW_DATE = 3,
  AIGEN_RAW_DEC2 = 4,
  AIGEN_RAW_STR = 5
} aigen_raw_type;

typedef struct {
  const char *name;
  aigen_raw_type type;
} aigen_raw_column;

typedef struct aigen_raw_table aigen_raw_table;

int aigen_raw_open(const char *path, const aigen_raw_column *columns,
                   size_t column_count, aigen_raw_table **out, char *error,
                   size_t capacity);
void aigen_raw_close(aigen_raw_table *table);
uint64_t aigen_raw_rows(const aigen_raw_table *table);
uint64_t aigen_raw_bytes(const aigen_raw_table *table);
const int32_t *aigen_raw_i32(const aigen_raw_table *table, size_t column);
const int32_t *aigen_raw_date(const aigen_raw_table *table, size_t column);
const int64_t *aigen_raw_i64(const aigen_raw_table *table, size_t column);
const int64_t *aigen_raw_dec2(const aigen_raw_table *table, size_t column);
const double *aigen_raw_f64(const aigen_raw_table *table, size_t column);
const char *const *aigen_raw_str(const aigen_raw_table *table, size_t column);

#ifdef __cplusplus
}
#endif

#endif
