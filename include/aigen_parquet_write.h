/* Parquet V1 write vertical slice for the Q6 compact columns, with a
 * feature probe that recommends dictionary or plain encoding and a simple
 * Snappy compressor. IO bytes and write time are first-class outputs. */
#ifndef AIGEN_PARQUET_WRITE_H
#define AIGEN_PARQUET_WRITE_H

#include <stddef.h>
#include <stdint.h>

#define AIGEN_PARQUET_WRITE_SHIP  (1u << 0)
#define AIGEN_PARQUET_WRITE_QTY   (1u << 1)
#define AIGEN_PARQUET_WRITE_PRICE (1u << 2)
#define AIGEN_PARQUET_WRITE_DISC  (1u << 3)
#define AIGEN_PARQUET_WRITE_CODEC_POLICY_UNIFORM 0u
#define AIGEN_PARQUET_WRITE_CODEC_POLICY_PER_COLUMN 1u
#define AIGEN_PARQUET_WRITE_SNAPPY_SKIP_DEFAULT 32u

typedef struct {
  const char *path;
  uint64_t rows;
  const uint16_t *shipdate;
  const uint8_t *quantity;
  const uint8_t *discount;
  const uint32_t *price;
  uint32_t row_group_rows;
  uint32_t dictionary_mask;
  uint32_t codec;
  uint32_t codec_policy;
  uint32_t snappy_mask;
  uint32_t snappy_skip;
} aigen_parquet_write_spec;

typedef void (*aigen_parquet_pack_fn)(unsigned char *dst,
                                      const uint32_t *indices, uint64_t rows);
typedef void (*aigen_parquet_plain_fn)(unsigned char *dst, const uint32_t *keys,
                                       uint64_t rows);
typedef void (*aigen_parquet_plain_u8_fn)(unsigned char *dst,
                                          const uint8_t *keys, uint64_t rows);
typedef void (*aigen_parquet_plain_u16_fn)(unsigned char *dst,
                                           const uint16_t *keys, uint64_t rows);

/* Optional native encoder implementation supplied by a JIT lane; NULL fields
 * fall back to the scalar C paths. */
typedef struct {
  aigen_parquet_pack_fn pack[33];
  aigen_parquet_plain_fn plain_d1;
  aigen_parquet_plain_fn plain_d100;
  aigen_parquet_plain_u8_fn plain_u8_d1;
  aigen_parquet_plain_u8_fn plain_u8_d100;
  aigen_parquet_plain_u16_fn plain_u16_i32;
} aigen_parquet_write_encoders;

typedef struct {
  uint64_t bytes;
  uint64_t payload_bytes;
  uint32_t row_groups;
  uint32_t dictionary_chunks;
  uint32_t pages;
  uint32_t codec;
  uint32_t codec_policy;
  uint32_t snappy_mask;
  uint32_t snappy_skip;
  uint32_t jit_pack_chunks;
  uint32_t jit_plain_chunks;
} aigen_parquet_write_stats;

typedef struct {
  uint32_t ship_unique;
  uint32_t qty_unique;
  uint32_t disc_unique;
  uint32_t price_sample_rows;
  uint32_t price_sample_unique;
  uint32_t recommended_dictionary_mask;
  char reason[192];
  uint32_t recommended_snappy_mask;
} aigen_parquet_write_features;

int aigen_parquet_probe_write(const aigen_parquet_write_spec *spec,
                              aigen_parquet_write_features *out, char *error,
                              size_t cap);
int aigen_parquet_write_q6(const aigen_parquet_write_spec *spec,
                           aigen_parquet_write_stats *stats, char *error,
                           size_t cap);
int aigen_parquet_write_q6_encoders(
    const aigen_parquet_write_spec *spec,
    const aigen_parquet_write_encoders *encoders,
    aigen_parquet_write_stats *stats, char *error, size_t cap);

#endif
