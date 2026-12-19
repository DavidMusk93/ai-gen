#ifndef AIGEN_PARQUET_LANE_H
#define AIGEN_PARQUET_LANE_H

#include "aigen_parquet.h"
#include "jitkit.h"

typedef struct {
  jitkit_engine *engine;
  aigen_parquet_q6_fn scan;
  jitkit_target_info target;
  jitkit_ledger ledger;
} aigen_parquet_lane;

int aigen_parquet_lane_prepare(aigen_parquet_lane *lane, int native,
                               char *error, size_t cap);
int aigen_parquet_lane_release(aigen_parquet_lane *lane, char *error,
                               size_t cap);

#endif
