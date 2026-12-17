#ifndef FLOW_FIXTURE_H
#define FLOW_FIXTURE_H
#include "aigen_flow.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      fprintf(stderr, "flow failed line %d: %s\n", __LINE__, #x);              \
      exit(1);                                                                 \
    }                                                                          \
  } while (0)
static aigen_flow_data fixture(uint64_t rows) {
  aigen_flow_data d = {0};
  d.rows = rows;
  for (unsigned c = 0; c < AIGEN_FLOW_COLUMNS; ++c) {
    void *p = calloc(rows ? (size_t)rows : 1, aigen_flow_width[c]);
    CHECK(p);
    d.column[c] = p;
  }
  for (uint64_t r = 0; r < rows; ++r) {
    ((uint16_t *)d.column[0])[r] = r % 7 == 5 ? 10472 : 10471;
    ((uint8_t *)d.column[1])[r] = (uint8_t)(r % 50 + 1);
    ((uint8_t *)d.column[2])[r] = (uint8_t)(r % 11);
    ((uint32_t *)d.column[3])[r] = (uint32_t)(r % 1000 + 1);
    ((uint8_t *)d.column[4])[r] = (uint8_t)(r % 9);
    ((uint8_t *)d.column[5])[r] = (uint8_t)((r % 6) / 2);
    ((uint8_t *)d.column[6])[r] = (uint8_t)(r % 2);
  }
  char error[256];
  CHECK(aigen_flow_measure(&d, error, sizeof error));
  return d;
}
static void fixture_close(aigen_flow_data *d) {
  for (unsigned c = 0; c < AIGEN_FLOW_COLUMNS; ++c)
    free((void *)d->column[c]);
}
#endif
