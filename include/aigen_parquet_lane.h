#ifndef AIGEN_PARQUET_LANE_H
#define AIGEN_PARQUET_LANE_H

#include "aigen_parquet.h"
#include "jitkit.h"

typedef struct {
  jitkit_engine *engine;
  aigen_parquet_q6_narrow_fn scan;
  aigen_parquet_q6_feature_fn scan_features;
  aigen_parquet_decode_table decode;
  aigen_parquet_decode_map_table decode_map;
  jitkit_target_info target;
  jitkit_ledger ledger;
} aigen_parquet_lane;

int aigen_parquet_lane_prepare(aigen_parquet_lane *lane,
                               const aigen_parquet_prepared *prep, int native,
                               char *error, size_t cap);
int aigen_parquet_lane_release(aigen_parquet_lane *lane, char *error,
                               size_t cap);

#endif
