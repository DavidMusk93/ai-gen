#ifndef AIGEN_PARQUET_WRITE_LANE_H
#define AIGEN_PARQUET_WRITE_LANE_H

#include "aigen_parquet_write.h"
#include "jitkit.h"
#include <stddef.h>

typedef struct aigen_parquet_write_lane {
  jitkit_engine *engine;
  aigen_parquet_write_encoders encoders;
  jitkit_target_info target;
  jitkit_ledger ledger;
} aigen_parquet_write_lane;

int aigen_parquet_write_lane_prepare(aigen_parquet_write_lane *lane, int native,
                                     char *error, size_t cap);
int aigen_parquet_write_lane_release(aigen_parquet_write_lane *lane,
                                     char *error, size_t cap);

#endif
