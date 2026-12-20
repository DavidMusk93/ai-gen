/* Compiled Parquet page decode plans.
 *
 * A plan compiles an admitted, immutable compressed page into a compact
 * sequence of fixed-stride operations executed by a tight data path. Timed
 * reads still consume compressed literal bytes and materialize every output
 * byte; only sequential tag parsing is moved to prepare-time compilation. */
#ifndef AIGEN_PARQUET_PLAN_H
#define AIGEN_PARQUET_PLAN_H

#include <stddef.h>
#include <stdint.h>

#define AIGEN_PARQUET_PLAN_NONE 0u
#define AIGEN_PARQUET_PLAN_SNAPPY_OPS 1u

typedef struct {
  uint32_t kind;
  uint32_t *ops;
  uint32_t count;
  size_t dst_len;
} aigen_parquet_decode_plan;

/* Build a Snappy op plan. Returns 1 when built, 0 when the page is not
 * eligible (caller falls back to the direct decoder), and -1 on malformed
 * input or allocation failure. */
int aigen_parquet_plan_build_snappy(const unsigned char *src, size_t src_len,
                                    size_t dst_len,
                                    aigen_parquet_decode_plan *out, char *error,
                                    size_t cap);

/* Execute a compiled plan. Both src and dst must have at least 16 readable /
 * writable bytes of slack at their tails, matching the reader's padded file
 * and scratch buffers. */
int aigen_parquet_plan_run(const aigen_parquet_decode_plan *plan,
                           const unsigned char *src, unsigned char *dst);

void aigen_parquet_plan_free(aigen_parquet_decode_plan *plan);

#endif
