#include "aigen_q6.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

aigen_q6_plan aigen_q6_default_plan(void) {
  return (aigen_q6_plan){8766, 9131, 24, 5, 7};
}

int aigen_q6_admit(const aigen_q6_plan *p, uint64_t rows) {
  if (!p || p->date_lo >= p->date_hi || p->date_hi > 65536 ||
      p->quantity_hi > 256 || p->discount_lo > p->discount_hi ||
      p->discount_hi > 100) return 0;
  return !p->discount_hi || rows <= UINT64_MAX /
      ((uint64_t)UINT32_MAX * p->discount_hi);
}

static uint64_t little(const unsigned char *p, unsigned bytes) {
  uint64_t value = 0;
  for (unsigned i = 0; i < bytes; ++i) value |= (uint64_t)p[i] << (8 * i);
  return value;
}

int aigen_q6_load(const char *path, aigen_q6_data *d, char *err, size_t cap) {
  unsigned char header[64];
  uint64_t offsets[4], next = 64, rows;
  const uint64_t widths[4] = {2, 1, 1, 4};
  const uint16_t endian = 1;
  FILE *f = fopen(path, "rb");
  void *memory = NULL;
  memset(d, 0, sizeof *d);
  if (!f) { snprintf(err, cap, "cannot open Q6 input"); return 0; }
  if (*(const unsigned char *)&endian != 1 ||
      fread(header, 1, 64, f) != 64 || memcmp(header, "AIGQ6V1\0", 8) ||
      little(header + 8, 4) != 1 || little(header + 12, 4) != 4 ||
      little(header + 56, 8) != 0) goto invalid;
  rows = little(header + 16, 8);
  for (unsigned c = 0; c < 4; ++c) {
    if (next > UINT64_MAX - 63) goto invalid;
    next = (next + 63) & ~(uint64_t)63;
    offsets[c] = little(header + 24 + 8 * c, 8);
    if (offsets[c] != next || rows > (UINT64_MAX - next) / widths[c])
      goto invalid;
    next += rows * widths[c];
  }
  if (next > SIZE_MAX || next > INT64_MAX || fseek(f, 0, SEEK_END) ||
      ftell(f) < 0 || (uint64_t)ftell(f) != next || fseek(f, 0, SEEK_SET) ||
      posix_memalign(&memory, 64, (size_t)next)) goto invalid;
  if (fread(memory, 1, (size_t)next, f) != next) goto invalid;
  d->rows = rows;
  d->allocation = memory;
  d->date = (const uint16_t *)((const unsigned char *)memory + offsets[0]);
  d->quantity = (const unsigned char *)memory + offsets[1];
  d->discount = (const unsigned char *)memory + offsets[2];
  d->price = (const uint32_t *)((const unsigned char *)memory + offsets[3]);
  for (uint64_t i = 0; i < rows; ++i) if (d->discount[i] > 100) goto invalid;
  fclose(f);
  return 1;
invalid:
  free(memory);
  fclose(f);
  memset(d, 0, sizeof *d);
  snprintf(err, cap, "invalid Q6 header, size, byte order or discount domain");
  return 0;
}

void aigen_q6_close(aigen_q6_data *d) {
  free(d->allocation);
  memset(d, 0, sizeof *d);
}

aigen_q6_result aigen_q6_reference(const aigen_q6_data *d,
                                   const aigen_q6_plan *p) {
  aigen_q6_result r = {0, 0};
  for (uint64_t i = 0; i < d->rows; ++i)
    if (d->date[i] >= p->date_lo && d->date[i] < p->date_hi &&
        d->quantity[i] < p->quantity_hi && d->discount[i] >= p->discount_lo &&
        d->discount[i] <= p->discount_hi) {
      r.revenue += (uint64_t)d->price[i] * d->discount[i];
      ++r.count;
    }
  return r;
}

aigen_q6_result aigen_q6_run(const aigen_q6_data *d, aigen_q6_scratch *s,
                           aigen_q6_fn decode, aigen_q6_fn aggregate) {
  aigen_q6_io io = {0};
  io.decoded[0] = s->date; io.decoded[1] = s->quantity;
  io.decoded[2] = s->discount; io.decoded[3] = s->price;
  for (uint64_t base = 0; base < d->rows;) {
    io.rows = d->rows - base;
    if (io.rows > AIGEN_Q6_BATCH) io.rows = AIGEN_Q6_BATCH;
    io.input[0] = d->date + base; io.input[1] = d->quantity + base;
    io.input[2] = d->discount + base; io.input[3] = d->price + base;
    if (decode) decode(&io);
    aggregate(&io);
    base += io.rows;
  }
  return io.result;
}
