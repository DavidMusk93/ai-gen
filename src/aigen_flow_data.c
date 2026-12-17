#include "aigen_flow.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const unsigned aigen_flow_width[AIGEN_FLOW_COLUMNS] = {2, 1, 1, 4, 1, 1, 1};
const uint64_t aigen_flow_domain_max[AIGEN_FLOW_COLUMNS] = {
    65535, 255, 100, UINT32_MAX, 100, 2, 1};
uint64_t aigen_flow_value(const aigen_flow_data *d, unsigned c, uint64_t row) {
  if (aigen_flow_width[c] == 1)
    return ((const uint8_t *)d->column[c])[row];
  if (aigen_flow_width[c] == 2)
    return ((const uint16_t *)d->column[c])[row];
  return ((const uint32_t *)d->column[c])[row];
}
int aigen_flow_measure(aigen_flow_data *d, char *error, size_t cap) {
  for (unsigned c = 0; c < AIGEN_FLOW_COLUMNS; ++c) {
    if (d->rows && !d->column[c]) {
      snprintf(error, cap, "flow column %u: missing storage", c);
      return 0;
    }
    uint64_t lo = d->rows ? UINT64_MAX : 0, hi = 0;
    for (uint64_t r = 0; r < d->rows; ++r) {
      uint64_t v = aigen_flow_value(d, c, r);
      if (v > aigen_flow_domain_max[c]) {
        snprintf(error, cap, "flow column %u: value outside domain", c);
        return 0;
      }
      if (v < lo)
        lo = v;
      if (v > hi)
        hi = v;
    }
    d->range[c] = (aigen_flow_range){lo, hi};
  }
  return 1;
}
static uint64_t little(const unsigned char *p, unsigned n) {
  uint64_t value = 0;
  for (unsigned i = 0; i < n; ++i)
    value |= (uint64_t)p[i] << (i * 8);
  return value;
}
void aigen_flow_close(aigen_flow_data *d) {
  free(d->allocation);
  memset(d, 0, sizeof *d);
}
int aigen_flow_load(const char *path, aigen_flow_data *d, char *error,
                    size_t cap) {
  memset(d, 0, sizeof *d);
  FILE *f = fopen(path, "rb");
  unsigned char h[128];
  if (!f) {
    snprintf(error, cap, "flow load: cannot open input");
    return 0;
  }
  const uint16_t endian = 1;
  if (*(const uint8_t *)&endian != 1 || fread(h, 1, sizeof h, f) != sizeof h ||
      memcmp(h, "AIGFLOW1", 8) || little(h + 8, 4) != 1 ||
      little(h + 12, 4) != 7)
    goto invalid;
  for (unsigned i = 80; i < 128; ++i)
    if (h[i])
      goto invalid;
  d->rows = little(h + 16, 8);
  uint64_t offsets[7], end = 128;
  for (unsigned c = 0; c < 7; ++c) {
    if (end > SIZE_MAX - 63)
      goto invalid;
    end = (end + 63) & ~(uint64_t)63;
    offsets[c] = little(h + 24 + c * 8, 8);
    if (offsets[c] != end || d->rows > (SIZE_MAX - end) / aigen_flow_width[c])
      goto invalid;
    end += d->rows * aigen_flow_width[c];
  }
  if (fseek(f, 0, SEEK_END) || ftell(f) < 0 || (uint64_t)ftell(f) != end ||
      fseek(f, 0, SEEK_SET))
    goto invalid;
  if (posix_memalign(&d->allocation, 64, (size_t)end)) {
    snprintf(error, cap, "flow load: allocation failed");
    fclose(f);
    return 0;
  }
  if (fread(d->allocation, 1, (size_t)end, f) != end)
    goto invalid;
  fclose(f);
  for (unsigned c = 0; c < 7; ++c)
    d->column[c] = (unsigned char *)d->allocation + offsets[c];
  if (aigen_flow_measure(d, error, cap))
    return 1;
  aigen_flow_close(d);
  return 0;
invalid:
  snprintf(error, cap,
           "flow load: invalid header, canonical offsets or exact file size");
  fclose(f);
  aigen_flow_close(d);
  return 0;
}
