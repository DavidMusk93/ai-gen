/* Per-node telemetry for the native full-chain optimization loop.
 *
 * Profiling is opt-in through aigen_rel_lane_run_profile; the normal lane
 * path does not call the clock per node. Fields are normalized facts for
 * scripts/fullchain_opt.py, not query-name policy inputs.
 */
#ifndef AIGEN_REL_PROFILE_H
#define AIGEN_REL_PROFILE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define AIGEN_REL_PROFILE_MAX_NODES 32u

typedef struct {
  uint32_t node_index;
  uint32_t kind;
  uint64_t input_rows;
  uint64_t output_rows;
  uint64_t build_rows;
  uint64_t probe_rows;
  uint64_t buckets;
  uint64_t elapsed_ns;
  uint64_t limit;
  /* Group: 0 hash, 1 sorted. Top-N: 0 full sort, 1 heap.
   * Scan: 0 direct materialization, 1 fused scan/filter, 2 tiled operator stream.
   * Filter: 1 selection vector, 2 fused scan/filter compact, 3 tiled stream filter.
   * Join: 0 direct probe, 1 tiled operator stream. */
  uint32_t mode;
  uint32_t selected_output;
  uint32_t fused;
  /* Scan late materialization: 1 when deferred payload columns decode only
   * selected rows after the first sample tile. */
  uint32_t lazy;
  uint32_t lazy_columns;
  uint64_t lazy_rows;
  /* Scan compact lazy: 1 when deferred columns store row offsets instead of
   * per-row slices and decode selected fields from mapped text. */
  uint32_t lazy_compact;
  /* Scan fan-out: consumer edges, executed tiled branches and dead columns. */
  uint32_t consumers;
  uint32_t branches;
  uint32_t skipped_columns;
  /* Scan raw-domain predicate pushdown: admitted flag, raw tile rows and
   * rows kept for typed verification after raw selection. raw_eligible marks
   * a filter shape compiled to a fast raw filter regardless of admission;
   * raw_columns counts distinct columns referenced by its predicates. */
  uint32_t raw_predicate;
  uint32_t scan_runtime_filter;
  uint64_t raw_rows;
  uint64_t raw_candidates;
  uint32_t raw_eligible;
  uint32_t raw_columns;
  /* Join: 1 when build side uses dense-domain direct arrays instead of hash. */
  uint32_t join_domain;
  /* Join: 1 when sorted unique build and probe keys stream through merge join. */
  uint32_t join_sorted_merge;
  /* Join probe ran on the sampled host hash-probe kernel. */
  uint32_t join_host_probe;
  /* Join built a compact view of the right input filtered by probe keys. */
  uint32_t join_prefilter;
  uint64_t join_prefilter_saved_rows;
  /* Filter: 1 when a host same-column numeric range filter was compiled. */
  uint32_t filter_host_range;
  /* Filter: 1 when a host int32 scalar comparison uses the SSE2 mask loop. */
  uint32_t filter_host_compare_simd;
  /* Group: 1 when the single integer/date key maps directly to group ids. */
  uint32_t group_domain;
  /* Group: 1 when host column-key kernels replace the generated group kernel. */
  uint32_t group_host;
  /* Group: 1 when the flow vector/DAG aggregate bridge handled the node. */
  uint32_t group_flow_bridge;
  /* Filter: 1 when boolean AND/OR short-circuits string-bearing operands. */
  uint32_t string_short_circuit;
} aigen_rel_node_profile;

typedef struct {
  uint32_t node_count;
  uint64_t execute_ns;
  aigen_rel_node_profile node[AIGEN_REL_PROFILE_MAX_NODES];
} aigen_rel_profile;

#ifdef __cplusplus
}
#endif

#endif
