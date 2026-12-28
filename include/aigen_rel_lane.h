#ifndef AIGEN_REL_LANE_H
#define AIGEN_REL_LANE_H

#include "aigen_rel.h"
#include "aigen_rel_codegen.h"
#include "aigen_rel_flow_bridge.h"
#include "aigen_rel_profile.h"
#include "jitkit.h"

struct lane_scan_pool;
struct lane_flow_group_bridge;

typedef struct {
  uint64_t reserved_bytes;
  uint64_t live_blocks;
  uint64_t peak_live_bytes;
  uint64_t acquisitions;
  uint64_t releases;
  uint64_t buddy_reused_allocations;
  uint64_t buddy_backing_allocations;
} aigen_rel_scan_pool_stats;

typedef struct {
  jitkit_engine *engine;
  aigen_rel_kernel_fn filter[AIGEN_REL_MAX_NODES];
  void *host_filter[AIGEN_REL_MAX_NODES];
  aigen_rel_kernel_fn project[AIGEN_REL_MAX_NODES];
  void *host_project[AIGEN_REL_MAX_NODES];
  aigen_rel_kernel_fn join_build[AIGEN_REL_MAX_NODES];
  aigen_rel_kernel_fn join_probe[AIGEN_REL_MAX_NODES];
  void *host_probe[AIGEN_REL_MAX_NODES];
  aigen_rel_kernel_fn join_build_swap[AIGEN_REL_MAX_NODES];
  aigen_rel_kernel_fn join_probe_swap[AIGEN_REL_MAX_NODES];
  aigen_rel_kernel_fn group[AIGEN_REL_MAX_NODES];
  jitkit_target_info target;
  jitkit_ledger ledger;
  struct lane_scan_pool *scan_pool;
  struct lane_flow_group_bridge *flow_group;
} aigen_rel_lane;

int aigen_rel_lane_prepare(const aigen_rel_plan *plan, int native,
                           aigen_rel_lane **out, char *error,
                           size_t capacity);
int aigen_rel_lane_run(aigen_rel_lane *lane, const aigen_rel_plan *plan,
                       aigen_rel_result *result, char *error,
                       size_t capacity);
int aigen_rel_lane_run_profile(aigen_rel_lane *lane,
                               const aigen_rel_plan *plan,
                               aigen_rel_result *result,
                               aigen_rel_profile *profile, char *error,
                               size_t capacity);
int aigen_rel_lane_release(aigen_rel_lane *lane, char *error,
                           size_t capacity);
void aigen_rel_lane_scan_pool_stats(const aigen_rel_lane *lane,
                                    aigen_rel_scan_pool_stats *out);
void aigen_rel_lane_flow_bridge_stats(const aigen_rel_lane *lane,
                                      aigen_rel_flow_bridge_stats *out);

#endif
