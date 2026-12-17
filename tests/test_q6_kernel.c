#include "aigen_q6_lane.h"
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "Q6 kernel failed line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static int equal(aigen_q6_result a, aigen_q6_result b) {
  return a.revenue == b.revenue && a.count == b.count;
}
int main(void) {
  enum { ROWS = 4097 };
  uint16_t date[ROWS]; uint8_t qty[ROWS], disc[ROWS]; uint32_t price[ROWS];
  const uint16_t dates[7] = {8766, 8766, 9131, 9130, 8765, 8766, 9129};
  const uint8_t quantities[7] = {23, 24, 23, 23, 22, 21, 23};
  const uint8_t discounts[7] = {5, 5, 7, 7, 6, 4, 6};
  for (unsigned i = 0; i < ROWS; ++i) {
    date[i] = dates[i % 7]; qty[i] = quantities[i % 7]; disc[i] = discounts[i % 7];
    price[i] = i < 7 ? i + 1 : UINT32_MAX;
  }
  /* Ensure the final one-row batch is selected in the production batch width. */
  date[ROWS - 1] = 8766; qty[ROWS - 1] = 23; disc[ROWS - 1] = 5;
  aigen_q6_scratch *scratch = malloc(sizeof *scratch); CHECK(scratch);
  aigen_q6_plan p = aigen_q6_default_plan(); char err[512];
  const unsigned counts[] = {0, 1, 7, 2047, 2048, 2049, 4096, 4097};
  for (int native = 0; native < 2; ++native) for (int staged = 0; staged < 2; ++staged) {
    aigen_q6_lane lane;
    if (!aigen_q6_prepare(&lane, &p, staged, native, err, sizeof err)) {
      fprintf(stderr, "%s\n", err); return 1;
    }
    for (unsigned k = 0; k < sizeof counts / sizeof *counts; ++k) {
      aigen_q6_data d = {counts[k], date, qty, disc, price, NULL};
      aigen_q6_result oracle = aigen_q6_reference(&d, &p);
      CHECK(equal(aigen_q6_run(&d, scratch, lane.decode, lane.aggregate), oracle));
      CHECK(equal(aigen_q6_run(&d, scratch, lane.decode, lane.aggregate), oracle));
      /* Replay the model counterexample in real generated code. Removing the
       * selected final row must change both SUM and COUNT. */
      if (!staged && d.rows == 7) {
        CHECK(oracle.revenue == 75 && oracle.count == 3);
        d.rows = 6;
        aigen_q6_result mutant = aigen_q6_run(&d, scratch, lane.decode, lane.aggregate);
        CHECK(mutant.revenue == 33 && mutant.count == 2 && !equal(mutant, oracle));
      }
      if (!staged && d.rows == ROWS) {
        d.rows = d.rows / AIGEN_Q6_BATCH * AIGEN_Q6_BATCH;
        aigen_q6_result mutant = aigen_q6_run(&d, scratch, lane.decode, lane.aggregate);
        CHECK(oracle.count == mutant.count + 1);
        CHECK(oracle.revenue - mutant.revenue == (uint64_t)UINT32_MAX * 5);
      }
    }
    CHECK(aigen_q6_release(&lane, err, sizeof err));
  }
  free(scratch); puts("Q6 staged/fused generic/native: exact zero, boundaries, full and partial batches; DropTail replay fails; mappings zero");
  return 0;
}
