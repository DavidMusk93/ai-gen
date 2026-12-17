#ifndef AIGEN_Q6_LANE_H
#define AIGEN_Q6_LANE_H
#include "aigen_q6.h"
#include "jitkit.h"
typedef struct {
  jitkit_engine *engine;
  aigen_q6_fn decode, aggregate;
  jitkit_target_info target;
  jitkit_ledger ledger;
} aigen_q6_lane;
int aigen_q6_prepare(aigen_q6_lane *, const aigen_q6_plan *, int staged,
                    int native, char *, size_t);
int aigen_q6_release(aigen_q6_lane *, char *, size_t);
#endif
