/* Fixed-schema Q6: integer revenue atoms are 1/10000 currency units.
 * Encoded input is immutable; each visit owns one 2048-row decode buffer. */
#ifndef AIGEN_Q6_H
#define AIGEN_Q6_H
#include <stddef.h>
#include <stdint.h>

#define AIGEN_Q6_BATCH 2048u
typedef struct {
  uint32_t date_lo, date_hi, quantity_hi, discount_lo, discount_hi;
} aigen_q6_plan;
typedef struct {
  uint64_t rows;
  const uint16_t *date;
  const uint8_t *quantity, *discount;
  const uint32_t *price;
  void *allocation;
} aigen_q6_data;
typedef struct { uint64_t revenue, count; } aigen_q6_result;
typedef struct {
  uint64_t rows;
  const void *input[4];
  void *decoded[4];
  aigen_q6_result result;
} aigen_q6_io;
typedef struct {
  uint32_t date[AIGEN_Q6_BATCH], quantity[AIGEN_Q6_BATCH];
  uint64_t discount[AIGEN_Q6_BATCH], price[AIGEN_Q6_BATCH];
} aigen_q6_scratch;
typedef void (*aigen_q6_fn)(aigen_q6_io *);

aigen_q6_plan aigen_q6_default_plan(void);
int aigen_q6_admit(const aigen_q6_plan *, uint64_t rows);
int aigen_q6_load(const char *, aigen_q6_data *, char *, size_t);
void aigen_q6_close(aigen_q6_data *);
aigen_q6_result aigen_q6_reference(const aigen_q6_data *, const aigen_q6_plan *);
/* Scheduling only: all decode/filter/product/reduction row work lives in IR. */
aigen_q6_result aigen_q6_run(const aigen_q6_data *, aigen_q6_scratch *,
                           aigen_q6_fn decode, aigen_q6_fn aggregate);
#endif
