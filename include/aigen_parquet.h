/* Minimal Parquet V1 read vertical slice: flat required columns, Thrift
 * compact metadata, Snappy, PLAIN and dictionary pages, RLE/bit-packed
 * dictionary indices, compact-domain conversion and a feature probe for
 * strategy selection. */
#ifndef AIGEN_PARQUET_H
#define AIGEN_PARQUET_H

#include <stddef.h>
#include <stdint.h>

#define AIGEN_PARQUET_MAX_COLUMNS 16u
#define AIGEN_PARQUET_MAX_ROW_GROUPS 256u
#define AIGEN_PARQUET_COLUMN_NAME 64u

/* Parquet physical types and encodings used by this slice. */
#define AIGEN_PARQUET_TYPE_INT32 1u
#define AIGEN_PARQUET_TYPE_DOUBLE 5u
#define AIGEN_PARQUET_ENCODING_PLAIN 0u
#define AIGEN_PARQUET_ENCODING_PLAIN_DICTIONARY 2u
#define AIGEN_PARQUET_ENCODING_RLE_DICTIONARY 8u
#define AIGEN_PARQUET_CODEC_UNCOMPRESSED 0u
#define AIGEN_PARQUET_CODEC_SNAPPY 1u
#define AIGEN_PARQUET_CODEC_LZ4_RAW 7u

typedef enum {
  AIGEN_PARQUET_STRATEGY_NONE = 0,
  AIGEN_PARQUET_STRATEGY_FUSED_DICT = 1,
  AIGEN_PARQUET_STRATEGY_EAGER_COMPACT = 2
} aigen_parquet_strategy;

typedef struct {
  char name[AIGEN_PARQUET_COLUMN_NAME];
  uint32_t type;
  uint32_t codec;
  uint32_t data_pages;
  uint32_t dict_pages;
  uint64_t values;
  uint32_t max_dict_values;
  uint64_t compressed_bytes;
  uint64_t uncompressed_bytes;
  int dictionary_encoded;
  int plain_encoded;
} aigen_parquet_column_feature;

typedef struct {
  uint64_t rows;
  uint32_t row_groups;
  uint32_t columns;
  aigen_parquet_column_feature column[AIGEN_PARQUET_MAX_COLUMNS];
  aigen_parquet_strategy recommended;
  char reason[192];
} aigen_parquet_features;

typedef struct aigen_parquet aigen_parquet;

/* Q6 constants on the compact unsigned domains used by the flow engine:
 * shipdate epoch days, quantity, discount percent, price times discount in
 * 10000-scale atoms. */
typedef struct {
  uint32_t ship_lo;
  uint32_t ship_hi;
  uint32_t quantity_lt;
  uint32_t discount_lo;
  uint32_t discount_hi;
} aigen_parquet_q6_plan;

aigen_parquet_q6_plan aigen_parquet_q6_plan_default(void);

typedef struct {
  uint64_t sum;
  uint64_t count;
} aigen_parquet_result;

typedef struct {
  uint64_t rows;
  const uint32_t *ship_idx;
  const uint8_t *ship_mask;
  const uint32_t *qty_idx;
  const uint8_t *qty_mask;
  const uint32_t *disc_idx;
  const uint8_t *disc_mask;
  const uint8_t *disc_weight;
  const double *price;
} aigen_parquet_q6_batch;

typedef void (*aigen_parquet_q6_fn)(const aigen_parquet_q6_batch *batch,
                                    aigen_parquet_result *result);

typedef struct {
  uint64_t rows;
  const void *ship_idx;
  const uint8_t *ship_mask;
  const void *qty_idx;
  const uint8_t *qty_mask;
  const void *disc_idx;
  const uint8_t *disc_mask;
  const uint8_t *disc_weight;
  const double *price;
} aigen_parquet_q6_narrow_batch;

typedef void (*aigen_parquet_q6_narrow_fn)(
    const aigen_parquet_q6_narrow_batch *batch, aigen_parquet_result *result);

typedef void (*aigen_parquet_decode_fn)(const unsigned char *stream,
                                        uint32_t rows, void *out);

typedef struct {
  aigen_parquet_decode_fn column[3][33];
} aigen_parquet_decode_table;

typedef void (*aigen_parquet_decode_map_fn)(const unsigned char *stream,
                                            uint32_t rows, unsigned char *out,
                                            const uint8_t *map);
typedef struct {
  aigen_parquet_decode_map_fn column[3][33];
} aigen_parquet_decode_map_table;

typedef struct {
  uint64_t rows;
  const uint8_t *ship_feature;
  const uint8_t *qty_feature;
  const uint8_t *disc_feature;
  const double *price;
} aigen_parquet_q6_feature_batch;

typedef void (*aigen_parquet_q6_feature_fn)(
    const aigen_parquet_q6_feature_batch *batch, aigen_parquet_result *result);

typedef struct {
  aigen_parquet_q6_feature_fn scan;
  const aigen_parquet_decode_map_table *decode_map;
} aigen_parquet_q6_feature_kernels;

typedef struct aigen_parquet_prepared aigen_parquet_prepared;

int aigen_parquet_open(const char *path, aigen_parquet **out, char *error,
                       size_t cap);
void aigen_parquet_close(aigen_parquet *pq);
int aigen_parquet_probe(const aigen_parquet *pq, aigen_parquet_features *out,
                        char *error, size_t cap);
const char *aigen_parquet_strategy_name(aigen_parquet_strategy strategy);

int aigen_parquet_prepare_read(const aigen_parquet *pq,
                               const aigen_parquet_q6_plan *plan,
                               aigen_parquet_strategy strategy,
                               aigen_parquet_prepared **out, char *error,
                               size_t cap);
void aigen_parquet_prepared_close(aigen_parquet_prepared *prep);
aigen_parquet_strategy
aigen_parquet_prepared_strategy(const aigen_parquet_prepared *prep);

int aigen_parquet_decode_compact(aigen_parquet_prepared *prep, void *shipdate,
                                 void *quantity, void *discount, void *price,
                                 char *error, size_t cap);
int aigen_parquet_scan_fused(aigen_parquet_prepared *prep,
                             aigen_parquet_q6_fn kernel,
                             aigen_parquet_result *result, char *error,
                             size_t cap);
void aigen_parquet_prepared_decode_info(const aigen_parquet_prepared *prep,
                                        uint32_t index_bytes[3],
                                        uint64_t width_masks[3]);
void aigen_parquet_prepared_plan_info(const aigen_parquet_prepared *prep,
                                      uint64_t *plans, uint64_t *ops,
                                      uint64_t *bytes);
int aigen_parquet_scan_fused_narrow(
    aigen_parquet_prepared *prep, aigen_parquet_q6_narrow_fn kernel,
    const aigen_parquet_decode_table *decode, aigen_parquet_result *result,
    char *error, size_t cap);
int aigen_parquet_scan_fused_features(
    aigen_parquet_prepared *prep,
    const aigen_parquet_q6_feature_kernels *kernels,
    aigen_parquet_result *result, char *error, size_t cap);

#endif
