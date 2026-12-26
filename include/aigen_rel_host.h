/* Host scalar filter kernels: tight typed loops for flat numeric predicates
 * and row-kernel LIKE filters, with exact typed comparison semantics. */
#ifndef AIGEN_REL_HOST_H
#define AIGEN_REL_HOST_H

#include "aigen_rel.h"
#include "aigen_rel_exec.h"

typedef enum {
  AIGEN_REL_HOST_CMP_EQ = 0,
  AIGEN_REL_HOST_CMP_NE,
  AIGEN_REL_HOST_CMP_LT,
  AIGEN_REL_HOST_CMP_LE,
  AIGEN_REL_HOST_CMP_GT,
  AIGEN_REL_HOST_CMP_GE
} aigen_rel_host_cmp;

typedef struct {
  uint32_t column;
  uint32_t other_column;
  aigen_rel_host_cmp cmp;
  uint8_t right_is_column;
  uint8_t left_wide;
  uint8_t right_wide;
  uint8_t reserved;
  int64_t constant;
} aigen_rel_host_leaf;

typedef enum {
  AIGEN_REL_HOST_FILTER_NONE = 0,
  AIGEN_REL_HOST_FILTER_COMPARE,
  AIGEN_REL_HOST_FILTER_LIKE
} aigen_rel_host_filter_kind;

typedef struct {
  aigen_rel_host_filter_kind kind;
  aigen_rel_host_leaf leaf;
  uint32_t like_column;
  uint32_t like_negate;
  const char *like_pattern;
  uint32_t like_pattern_length;
  aigen_rel_like_program like_program;
} aigen_rel_host_filter;

int aigen_rel_host_filter_compile(const aigen_rel_plan *plan,
                                  uint32_t node_index,
                                  aigen_rel_host_filter *filter);
void aigen_rel_host_filter_apply(const aigen_rel_host_filter *filter,
                                 uint64_t rows,
                                 const void *const *columns,
                                 const char *const *bases,
                                 const uint64_t *input_sel,
                                 uint64_t *output_sel,
                                 uint64_t *out_rows);

#endif
