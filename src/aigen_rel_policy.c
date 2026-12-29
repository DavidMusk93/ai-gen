#include "aigen_rel_policy.h"

uint64_t aigen_rel_policy_next_power_of_two(uint64_t value) {
  uint64_t result = 16;
  while (result < value && result <= (UINT64_MAX >> 1))
    result <<= 1;
  return result;
}

uint64_t aigen_rel_policy_group_buckets(uint64_t input_rows) {
  return aigen_rel_policy_next_power_of_two(input_rows + (input_rows >> 2) + 1u);
}

uint64_t aigen_rel_policy_group_domain_buckets(uint64_t input_rows,
                                               uint64_t domain) {
  uint64_t standard = aigen_rel_policy_group_buckets(input_rows);
  if (domain == 0 || domain >= input_rows)
    return standard;
  uint64_t target = domain + (domain >> 1) + 1u;
  if (target < domain)
    return standard;
  uint64_t bounded = aigen_rel_policy_next_power_of_two(target);
  return bounded < standard ? bounded : standard;
}

uint64_t aigen_rel_policy_join_buckets(uint64_t build_rows,
                                       uint64_t probe_rows) {
  if (probe_rows > build_rows) {
    if (build_rows > (UINT64_MAX - 1u) / 2u)
      return aigen_rel_policy_next_power_of_two(build_rows);
    if (probe_rows > build_rows * 2u)
      return aigen_rel_policy_next_power_of_two(build_rows * 2u + 1u);
  }
  uint64_t target = build_rows + (build_rows >> 2);
  if (target < build_rows || target == UINT64_MAX)
    return aigen_rel_policy_next_power_of_two(build_rows);
  return aigen_rel_policy_next_power_of_two(target + 1u);
}

aigen_rel_group_mode aigen_rel_policy_group_mode(int sorted_probe) {
  return sorted_probe ? AIGEN_REL_GROUP_MODE_SORTED : AIGEN_REL_GROUP_MODE_HASH;
}

aigen_rel_topn_mode aigen_rel_policy_topn_mode(uint64_t rows, uint64_t limit,
                                               uint32_t key_count) {
  (void)key_count;
  if (rows == 0 || limit == 0 || limit >= rows)
    return AIGEN_REL_TOPN_MODE_FULL;
  if (limit <= 1024u && rows >= limit * 4u)
    return AIGEN_REL_TOPN_MODE_HEAP;
  return AIGEN_REL_TOPN_MODE_FULL;
}

int aigen_rel_policy_scan_filter_fuse(uint64_t sampled_rows,
                                      uint64_t sampled_passed) {
  if (sampled_rows < AIGEN_REL_SCAN_FILTER_MIN_SAMPLE)
    return 0;
  return sampled_passed <= sampled_rows / 2u;
}

int aigen_rel_policy_scan_operator_fuse(uint64_t row_bound) {
  return row_bound >= AIGEN_REL_SCAN_OPERATOR_MIN_ROWS;
}

int aigen_rel_policy_scan_operator_admit(uint32_t column_count,
                                         uint64_t sampled_rows,
                                         uint64_t sampled_passed,
                                         uint64_t estimated_terminal_rows,
                                         uint64_t row_bytes) {
  if (column_count < AIGEN_REL_SCAN_OPERATOR_MIN_COLUMNS)
    return 0;
  if (sampled_rows == 0)
    return 0;
  if (sampled_passed > sampled_rows)
    sampled_passed = sampled_rows;
  if (sampled_passed > sampled_rows / 2u)
    return 1;
  if (estimated_terminal_rows == 0 || row_bytes == 0)
    return 0;
  if (estimated_terminal_rows > UINT64_MAX / row_bytes)
    return 1;
  return estimated_terminal_rows * row_bytes >=
         AIGEN_REL_SCAN_OPERATOR_DENSE_MIN_BYTES;
}

int aigen_rel_policy_scan_lazy_admit(uint32_t lazy_columns,
                                     uint32_t column_count,
                                     uint64_t sampled_rows,
                                     uint64_t sampled_passed) {
  if (lazy_columns == 0 || column_count == 0 ||
      lazy_columns > column_count ||
      sampled_rows < AIGEN_REL_SCAN_FILTER_MIN_SAMPLE)
    return 0;
  if (sampled_passed > sampled_rows)
    sampled_passed = sampled_rows;
  return sampled_passed <= sampled_rows / 2u;
}

int aigen_rel_policy_scan_lazy_compact_admit(uint32_t lazy_columns,
                                             uint32_t column_count,
                                             uint64_t sampled_rows,
                                             uint64_t sampled_passed) {
  if (!aigen_rel_policy_scan_lazy_admit(lazy_columns, column_count,
                                        sampled_rows, sampled_passed))
    return 0;
  /* Vectorized compact-lazy decode makes compact offsets pay for the full
   * lazy-admitted selectivity range (<= 1/2), avoiding row slice stores. */
  return sampled_passed <= sampled_rows;
}

int aigen_rel_policy_join_host_probe_admit(uint64_t sampled_rows,
                                           uint64_t sampled_matched) {
  if (sampled_rows == 0)
    return 0;
  if (sampled_matched > sampled_rows)
    sampled_matched = sampled_rows;
  return sampled_matched <= sampled_rows / 3u;
}

int aigen_rel_policy_scan_filter_admit(uint32_t lazy_columns,
                                       uint32_t column_count,
                                       uint64_t sampled_rows,
                                       uint64_t sampled_passed) {
  (void)lazy_columns;
  (void)column_count;
  return aigen_rel_policy_scan_filter_fuse(sampled_rows, sampled_passed);
}

int aigen_rel_policy_group_domain_admit(uint64_t input_rows,
                                        uint64_t span) {
  if (input_rows < AIGEN_REL_GROUP_DOMAIN_MIN_ROWS || span == 0 ||
      span > AIGEN_REL_GROUP_DOMAIN_MAX_SPAN)
    return 0;
  return span <= input_rows;
}

int aigen_rel_policy_join_runtime_filter_admit(uint64_t build_rows,
                                               uint64_t probe_rows,
                                               uint64_t span) {
  if (build_rows < AIGEN_REL_JOIN_RUNTIME_FILTER_MIN_BUILD ||
      probe_rows < AIGEN_REL_JOIN_RUNTIME_FILTER_MIN_BUILD *
                       AIGEN_REL_JOIN_RUNTIME_FILTER_MIN_SKEW ||
      span == 0 || span > AIGEN_REL_JOIN_RUNTIME_FILTER_MAX_SPAN)
    return 0;
  return build_rows <= probe_rows / AIGEN_REL_JOIN_RUNTIME_FILTER_MIN_SKEW;
}

int aigen_rel_policy_join_domain_admit(uint64_t build_rows,
                                       uint64_t probe_rows,
                                       uint64_t span) {
  if (build_rows < AIGEN_REL_JOIN_DOMAIN_MIN_ROWS ||
      probe_rows < AIGEN_REL_JOIN_DOMAIN_MIN_ROWS)
    return 0;
  if (span == 0 || span > AIGEN_REL_JOIN_DOMAIN_MAX_SPAN)
    return 0;
  if (probe_rows <= build_rows) {
    if (build_rows > (UINT64_MAX - 4096u) / 4u)
      return 1;
    return span <= build_rows * 4u + 4096u;
  }
  if (build_rows < AIGEN_REL_JOIN_DOMAIN_PROBE_MIN_BUILD ||
      build_rows > UINT16_MAX ||
      probe_rows < build_rows * 4u)
    return 0;
  return span <= AIGEN_REL_JOIN_DOMAIN_PROBE_MAX_SPAN;
}

int aigen_rel_policy_join_prefilter_admit(uint64_t probe_rows,
                                          uint64_t build_rows) {
  if (probe_rows < AIGEN_REL_JOIN_PREFILTER_MIN_PROBE ||
      build_rows < AIGEN_REL_JOIN_PREFILTER_MIN_BUILD)
    return 0;
  return probe_rows <= build_rows / 2u;
}

int aigen_rel_policy_scan_raw_admit(int predicate_supported,
                                    uint32_t predicate_columns,
                                    uint64_t sampled_rows,
                                    uint64_t sampled_passed) {
  return predicate_supported &&
         predicate_columns >= AIGEN_REL_SCAN_RAW_MIN_PREDICATE_COLUMNS &&
         aigen_rel_policy_scan_filter_fuse(sampled_rows, sampled_passed);
}

int aigen_rel_policy_scan_fanout_admit(uint32_t branch_count,
                                       uint64_t row_bound) {
  return branch_count >= AIGEN_REL_SCAN_FANOUT_MIN_BRANCHES &&
         aigen_rel_policy_scan_operator_fuse(row_bound);
}

int aigen_rel_policy_join_stream_order(uint64_t candidate_rows,
                                       uint64_t current_rows) {
  return candidate_rows > current_rows;
}

const char *aigen_rel_policy_group_mode_name(aigen_rel_group_mode mode) {
  return mode == AIGEN_REL_GROUP_MODE_SORTED ? "sorted" : "hash";
}

const char *aigen_rel_policy_topn_mode_name(aigen_rel_topn_mode mode) {
  return mode == AIGEN_REL_TOPN_MODE_HEAP ? "heap" : "full_sort";
}
