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

uint64_t aigen_rel_policy_next_power_of_two(uint64_t value);
uint64_t aigen_rel_policy_group_buckets(uint64_t input_rows);
uint64_t aigen_rel_policy_join_buckets(uint64_t build_rows,
                                       uint64_t probe_rows);
aigen_rel_group_mode aigen_rel_policy_group_mode(int sorted_probe);
aigen_rel_topn_mode aigen_rel_policy_topn_mode(uint64_t rows, uint64_t limit,
                                               uint32_t key_count);
const char *aigen_rel_policy_group_mode_name(aigen_rel_group_mode mode);
const char *aigen_rel_policy_topn_mode_name(aigen_rel_topn_mode mode);

#ifdef __cplusplus
}
#endif

#endif
