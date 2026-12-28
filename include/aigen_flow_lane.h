#ifndef AIGEN_FLOW_LANE_H
#define AIGEN_FLOW_LANE_H
#include "aigen_flow.h"
#include "jitkit.h"
typedef struct {
  jitkit_engine *engine;
  aigen_flow_fn aggregate, finalize;
  jitkit_target_info target;
  jitkit_ledger ledger;
} aigen_flow_lane;
int aigen_flow_prepare(aigen_flow_lane *, const aigen_flow_plan *,
                       const aigen_flow_data *, aigen_flow_strategy, int native,
                       char *, size_t);
/* Load the flow aggregate/finalize module into an existing jitkit engine.
 * Used by the full-chain lane so flow aggregation reuses its engine and
 * compile budget instead of creating a second JIT. */
int aigen_flow_prepare_shared(jitkit_engine *engine, const aigen_flow_plan *,
                              const aigen_flow_data *,
                              aigen_flow_strategy, aigen_flow_fn *aggregate,
                              aigen_flow_fn *finalize, char *, size_t);
int aigen_flow_prepare_shared_layout(
    jitkit_engine *engine, const aigen_flow_plan *, const aigen_flow_data *,
    const aigen_flow_layout *, aigen_flow_strategy, aigen_flow_fn *aggregate,
    aigen_flow_fn *finalize, char *, size_t);
int aigen_flow_release(aigen_flow_lane *, char *, size_t);
#endif
