/* Runtime policy decisions for the native relational pipeline.
 *
 * Policy inputs are normalized execution facts, never query names. The
 * framework profiles these choices and matches declarative rules to produce
 * falsifiable optimization hypotheses without changing semantics.
 */
#ifndef AIGEN_REL_POLICY_H
#define AIGEN_REL_POLICY_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  AIGEN_REL_GROUP_MODE_HASH = 0,
  AIGEN_REL_GROUP_MODE_SORTED = 1
} aigen_rel_group_mode;

typedef enum {
  AIGEN_REL_TOPN_MODE_FULL = 0,
  AIGEN_REL_TOPN_MODE_HEAP = 1
} aigen_rel_topn_mode;

typedef enum {
  AIGEN_REL_FILTER_MODE_SELECTION = 1,
  AIGEN_REL_FILTER_MODE_FUSED = 2
} aigen_rel_filter_mode;

#define AIGEN_REL_SCAN_FILTER_TILE_ROWS 2048u
#define AIGEN_REL_SCAN_FILTER_MIN_SAMPLE 64u
#define AIGEN_REL_SCAN_OPERATOR_MIN_ROWS 2048u
#define AIGEN_REL_SCAN_OPERATOR_MIN_COLUMNS 3u
#define AIGEN_REL_SCAN_OPERATOR_DENSE_MIN_BYTES (12u << 20)
#define AIGEN_REL_SCAN_FANOUT_MIN_BRANCHES 2u
#define AIGEN_REL_SCAN_RAW_MIN_PREDICATE_COLUMNS 2u
#define AIGEN_REL_JOIN_DOMAIN_MIN_ROWS 1024u
#define AIGEN_REL_JOIN_DOMAIN_MAX_SPAN (4u << 20)
#define AIGEN_REL_JOIN_DOMAIN_PROBE_MIN_BUILD 4096u
#define AIGEN_REL_JOIN_DOMAIN_PROBE_MAX_SPAN (1u << 20)
#define AIGEN_REL_JOIN_RUNTIME_FILTER_MIN_BUILD 256u
#define AIGEN_REL_JOIN_RUNTIME_FILTER_MIN_SKEW 16u
#define AIGEN_REL_JOIN_RUNTIME_FILTER_MAX_SPAN (1u << 24)
#define AIGEN_REL_JOIN_PREFILTER_MIN_PROBE 64u
#define AIGEN_REL_JOIN_PREFILTER_MIN_BUILD 131072u
#define AIGEN_REL_JOIN_PREFILTER_MAX_WORDS (1u << 17)
#define AIGEN_REL_GROUP_DOMAIN_MIN_ROWS 1024u
#define AIGEN_REL_GROUP_DOMAIN_MAX_SPAN (4u << 20)

uint64_t aigen_rel_policy_next_power_of_two(uint64_t value);
uint64_t aigen_rel_policy_group_buckets(uint64_t input_rows);
uint64_t aigen_rel_policy_group_domain_buckets(uint64_t input_rows,
                                               uint64_t domain);
uint64_t aigen_rel_policy_join_buckets(uint64_t build_rows,
                                       uint64_t probe_rows);
aigen_rel_group_mode aigen_rel_policy_group_mode(int sorted_probe);
aigen_rel_topn_mode aigen_rel_policy_topn_mode(uint64_t rows, uint64_t limit,
                                               uint32_t key_count);
int aigen_rel_policy_scan_filter_fuse(uint64_t sampled_rows,
                                      uint64_t sampled_passed);
int aigen_rel_policy_scan_operator_fuse(uint64_t row_bound);
int aigen_rel_policy_scan_operator_admit(uint32_t column_count,
                                         uint64_t sampled_rows,
                                         uint64_t sampled_passed,
                                         uint64_t estimated_terminal_rows,
                                         uint64_t row_bytes);
int aigen_rel_policy_scan_filter_admit(uint32_t lazy_columns,
                                       uint32_t column_count,
                                       uint64_t sampled_rows,
                                       uint64_t sampled_passed);
int aigen_rel_policy_scan_lazy_admit(uint32_t lazy_columns,
                                     uint32_t column_count,
                                     uint64_t sampled_rows,
                                     uint64_t sampled_passed);
int aigen_rel_policy_scan_lazy_compact_admit(uint32_t lazy_columns,
                                             uint32_t column_count,
                                             uint64_t sampled_rows,
                                             uint64_t sampled_passed);
int aigen_rel_policy_join_host_probe_admit(uint64_t sampled_rows,
                                           uint64_t sampled_matched);
int aigen_rel_policy_join_runtime_filter_admit(uint64_t build_rows,
                                               uint64_t probe_rows,
                                               uint64_t span);
int aigen_rel_policy_join_domain_admit(uint64_t build_rows,
                                       uint64_t probe_rows,
                                       uint64_t span);
int aigen_rel_policy_join_prefilter_admit(uint64_t probe_rows,
                                          uint64_t build_rows);
int aigen_rel_policy_group_domain_admit(uint64_t input_rows,
                                        uint64_t span);
int aigen_rel_policy_scan_raw_admit(int predicate_supported,
                                    uint32_t predicate_columns,
                                    uint64_t sampled_rows,
                                    uint64_t sampled_passed);
int aigen_rel_policy_scan_fanout_admit(uint32_t branch_count,
                                       uint64_t row_bound);
int aigen_rel_policy_join_stream_order(uint64_t candidate_rows,
                                       uint64_t current_rows);
const char *aigen_rel_policy_group_mode_name(aigen_rel_group_mode mode);
const char *aigen_rel_policy_topn_mode_name(aigen_rel_topn_mode mode);

#ifdef __cplusplus
}
#endif

#endif
