/* Adapter that reuses the legacy flow vector/DAG aggregate compiler inside the
 * full-chain lane for eligible small-domain string-key group nodes. */
#ifndef AIGEN_REL_FLOW_BRIDGE_H
#define AIGEN_REL_FLOW_BRIDGE_H

#include "aigen_rel.h"
#include "aigen_flow.h"
#include "jitkit.h"

struct lane_flow_group_bridge;

typedef struct {
  uint64_t attempts;
  uint64_t used;
  uint64_t fallbacks;
  uint64_t encoded_rows;
} aigen_rel_flow_bridge_stats;

int aigen_rel_flow_group_prepare(
    const aigen_rel_plan *plan, uint32_t node_index, jitkit_engine *engine,
    struct lane_flow_group_bridge **out, char *error, size_t capacity);
/* Returns 1 when the bridge handled the group node, 0 to fall back to the
 * native lane group path. */
int aigen_rel_flow_group_run(struct lane_flow_group_bridge *bridge,
                             const aigen_rel_plan *plan, uint32_t node_index,
                             const aigen_rel_table *input,
                             aigen_rel_table *output, char *error,
                             size_t capacity);
/* Tiled chain streaming bridge: initialize once, apply one scan tile per call
 * (at most AIGEN_FLOW_BATCH selected rows), then finish into the group table.
 * apply returns 1 on success, 0 for a cheap fallback and -1 on a hard error. */
int aigen_rel_flow_group_stream_init(struct lane_flow_group_bridge *bridge,
                                     uint32_t node_index);
int aigen_rel_flow_group_stream_apply(
    struct lane_flow_group_bridge *bridge, const aigen_rel_plan *plan,
    uint32_t node_index, const aigen_rel_type *input_types,
    const void *const *data, const char *const *bases,
    const uint64_t *selection, uint64_t rows, aigen_flow_io *io, char *error,
    size_t capacity);
int aigen_rel_flow_group_stream_finish(
    struct lane_flow_group_bridge *bridge, const aigen_rel_plan *plan,
    uint32_t node_index, aigen_flow_io *io, aigen_rel_table *output,
    char *error, size_t capacity);
void aigen_rel_flow_group_release(struct lane_flow_group_bridge *bridge);
void aigen_rel_flow_group_stats(const struct lane_flow_group_bridge *bridge,
                                aigen_rel_flow_bridge_stats *out);

#endif
