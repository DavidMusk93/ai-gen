#include "aigen_rel_host.h"

#include <string.h>

static int host_numeric_column(const aigen_rel_node *schema, uint32_t column,
                               uint8_t *wide) {
  if (column >= schema->out_count)
    return 0;
  aigen_rel_type type = schema->out_types[column];
  if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE) {
    *wide = 0;
    return 1;
  }
  if (type == AIGEN_REL_TYPE_I64 || type == AIGEN_REL_TYPE_DEC2 ||
      type == AIGEN_REL_TYPE_DEC4 || type == AIGEN_REL_TYPE_DEC6) {
    *wide = 1;
    return 1;
  }
  return 0;
}

static int host_cmp_from_kind(aigen_rel_expr_kind kind,
                              aigen_rel_host_cmp *cmp) {
  switch (kind) {
  case AIGEN_REL_EXPR_EQ:
    *cmp = AIGEN_REL_HOST_CMP_EQ;
    return 1;
  case AIGEN_REL_EXPR_NE:
    *cmp = AIGEN_REL_HOST_CMP_NE;
    return 1;
  case AIGEN_REL_EXPR_LT:
    *cmp = AIGEN_REL_HOST_CMP_LT;
    return 1;
  case AIGEN_REL_EXPR_LE:
    *cmp = AIGEN_REL_HOST_CMP_LE;
    return 1;
  case AIGEN_REL_EXPR_GT:
    *cmp = AIGEN_REL_HOST_CMP_GT;
    return 1;
  case AIGEN_REL_EXPR_GE:
    *cmp = AIGEN_REL_HOST_CMP_GE;
    return 1;
  default:
    return 0;
  }
}

static aigen_rel_host_cmp host_swap_cmp(aigen_rel_host_cmp cmp) {
  switch (cmp) {
  case AIGEN_REL_HOST_CMP_LT:
    return AIGEN_REL_HOST_CMP_GT;
  case AIGEN_REL_HOST_CMP_LE:
    return AIGEN_REL_HOST_CMP_GE;
  case AIGEN_REL_HOST_CMP_GT:
    return AIGEN_REL_HOST_CMP_LT;
  case AIGEN_REL_HOST_CMP_GE:
    return AIGEN_REL_HOST_CMP_LE;
  default:
    return cmp;
  }
}

static int host_extract_leaf(const aigen_rel_plan *plan,
                             const aigen_rel_node *schema, uint32_t index,
                             aigen_rel_host_leaf *leaf) {
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  aigen_rel_host_cmp cmp = AIGEN_REL_HOST_CMP_EQ;
  if (!host_cmp_from_kind(expr->kind, &cmp))
    return 0;
  if (expr->left >= plan->expr_count || expr->right >= plan->expr_count)
    return 0;
  const aigen_rel_expr *left = &plan->expr[expr->left];
  const aigen_rel_expr *right = &plan->expr[expr->right];
  memset(leaf, 0, sizeof(*leaf));
  if (left->kind == AIGEN_REL_EXPR_COLUMN &&
      right->kind == AIGEN_REL_EXPR_COLUMN) {
    uint8_t left_wide = 0, right_wide = 0;
    if (!host_numeric_column(schema, left->column, &left_wide) ||
        !host_numeric_column(schema, right->column, &right_wide))
      return 0;
    leaf->column = left->column;
    leaf->other_column = right->column;
    leaf->cmp = cmp;
    leaf->right_is_column = 1;
    leaf->left_wide = left_wide;
    leaf->right_wide = right_wide;
    return 1;
  }
  if (left->kind == AIGEN_REL_EXPR_COLUMN &&
      right->kind == AIGEN_REL_EXPR_CONST_I64) {
    uint8_t left_wide = 0;
    if (!host_numeric_column(schema, left->column, &left_wide))
      return 0;
    leaf->column = left->column;
    leaf->cmp = cmp;
    leaf->left_wide = left_wide;
    leaf->constant = right->value;
    return 1;
  }
  if (left->kind == AIGEN_REL_EXPR_CONST_I64 &&
      right->kind == AIGEN_REL_EXPR_COLUMN) {
    uint8_t right_wide = 0;
    if (!host_numeric_column(schema, right->column, &right_wide))
      return 0;
    leaf->column = right->column;
    leaf->cmp = host_swap_cmp(cmp);
    leaf->left_wide = right_wide;
    leaf->constant = left->value;
    return 1;
  }
  return 0;
}

int aigen_rel_host_filter_compile(const aigen_rel_plan *plan,
                                  uint32_t node_index,
                                  aigen_rel_host_filter *filter) {
  if (!plan || !filter || node_index >= plan->node_count)
    return 0;
  memset(filter, 0, sizeof(*filter));
  const aigen_rel_node *node = &plan->node[node_index];
  if (node->kind != AIGEN_REL_NODE_FILTER)
    return 0;
  uint32_t input = node->u.filter.input;
  if (input >= plan->node_count)
    return 0;
  const aigen_rel_node *schema = &plan->node[input];
  uint32_t predicate = node->u.filter.predicate;
  if (predicate >= plan->expr_count)
    return 0;
  uint32_t like_index = predicate;
  uint32_t negate = 0;
  while (plan->expr[like_index].kind == AIGEN_REL_EXPR_NOT && negate < 16u) {
    negate ^= 1u;
    uint32_t child = plan->expr[like_index].left;
    if (child >= plan->expr_count || child == like_index)
      break;
    like_index = child;
  }
  if (plan->expr[like_index].kind == AIGEN_REL_EXPR_STR_LIKE) {
    const aigen_rel_expr *like = &plan->expr[like_index];
    if (like->left < plan->expr_count && like->right < plan->expr_count) {
      const aigen_rel_expr *column = &plan->expr[like->left];
      const aigen_rel_expr *literal = &plan->expr[like->right];
      if (column->kind == AIGEN_REL_EXPR_COLUMN &&
          column->column < schema->out_count &&
          schema->out_types[column->column] == AIGEN_REL_TYPE_STR &&
          literal->kind == AIGEN_REL_EXPR_CONST_STR) {
        filter->kind = AIGEN_REL_HOST_FILTER_LIKE;
        filter->like_column = column->column;
        filter->like_negate = negate;
        filter->like_pattern = literal->text ? literal->text : "";
        filter->like_pattern_length = literal->text_length;
        aigen_rel_like_compile_pattern(filter->like_pattern,
                                       filter->like_pattern_length,
                                       &filter->like_program);
        return 1;
      }
    }
  }
  aigen_rel_host_leaf leaf;
  if (!host_extract_leaf(plan, schema, predicate, &leaf))
    return 0;
  filter->kind = AIGEN_REL_HOST_FILTER_COMPARE;
  filter->leaf = leaf;
  return 1;
}

#define HOST_COMPARE_LOOP(LOAD_LEFT, LOAD_RIGHT, OP)                          \
  do {                                                                        \
    uint64_t selected = 0;                                                     \
    if (!input_sel) {                                                          \
      for (uint64_t row = 0; row < rows; ++row) {                              \
        uint64_t physical = row;                                               \
        if ((LOAD_LEFT) OP (LOAD_RIGHT))                                       \
          output_sel[selected++] = physical;                                   \
      }                                                                        \
    } else {                                                                   \
      for (uint64_t row = 0; row < rows; ++row) {                              \
        uint64_t physical = input_sel[row];                                    \
        if ((LOAD_LEFT) OP (LOAD_RIGHT))                                       \
          output_sel[selected++] = physical;                                   \
      }                                                                        \
    }                                                                          \
    *out_rows = selected;                                                      \
  } while (0)

#define HOST_COMPARE_SWITCH(LOAD_LEFT, LOAD_RIGHT)                            \
  switch (cmp) {                                                               \
  case AIGEN_REL_HOST_CMP_EQ:                                                  \
    HOST_COMPARE_LOOP(LOAD_LEFT, LOAD_RIGHT, ==);                              \
    break;                                                                     \
  case AIGEN_REL_HOST_CMP_NE:                                                  \
    HOST_COMPARE_LOOP(LOAD_LEFT, LOAD_RIGHT, !=);                              \
    break;                                                                     \
  case AIGEN_REL_HOST_CMP_LT:                                                  \
    HOST_COMPARE_LOOP(LOAD_LEFT, LOAD_RIGHT, <);                               \
    break;                                                                     \
  case AIGEN_REL_HOST_CMP_LE:                                                  \
    HOST_COMPARE_LOOP(LOAD_LEFT, LOAD_RIGHT, <=);                              \
    break;                                                                     \
  case AIGEN_REL_HOST_CMP_GT:                                                  \
    HOST_COMPARE_LOOP(LOAD_LEFT, LOAD_RIGHT, >);                               \
    break;                                                                     \
  default:                                                                     \
    HOST_COMPARE_LOOP(LOAD_LEFT, LOAD_RIGHT, >=);                              \
    break;                                                                     \
  }

void aigen_rel_host_filter_apply(const aigen_rel_host_filter *filter,
                                 uint64_t rows,
                                 const void *const *columns,
                                 const char *const *bases,
                                 const uint64_t *input_sel,
                                 uint64_t *output_sel, uint64_t *out_rows) {
  *out_rows = 0;
  if (!filter || rows == 0)
    return;
  switch (filter->kind) {
  case AIGEN_REL_HOST_FILTER_LIKE: {
    const aigen_raw_slice *slices =
        (const aigen_raw_slice *)columns[filter->like_column];
    uint64_t selected = aigen_rel_filter_like_rows(
        bases[filter->like_column], slices, rows, input_sel,
        filter->like_pattern, filter->like_pattern_length,
        &filter->like_program, (int)filter->like_negate, output_sel);
    *out_rows = selected;
    return;
  }
  case AIGEN_REL_HOST_FILTER_COMPARE: {
    const aigen_rel_host_leaf *leaf = &filter->leaf;
    aigen_rel_host_cmp cmp = leaf->cmp;
    const void *left_data = columns[leaf->column];
    int left_wide = leaf->left_wide;
    if (!leaf->right_is_column) {
      int64_t constant = leaf->constant;
      if (left_wide) {
        const int64_t *left = (const int64_t *)left_data;
        HOST_COMPARE_SWITCH(left[physical], constant);
      } else {
        const int32_t *left = (const int32_t *)left_data;
        HOST_COMPARE_SWITCH((int64_t)left[physical], constant);
      }
    } else {
      int right_wide = leaf->right_wide;
      const void *right_data = columns[leaf->other_column];
      if (left_wide) {
        const int64_t *left = (const int64_t *)left_data;
        if (right_wide) {
          const int64_t *right = (const int64_t *)right_data;
          HOST_COMPARE_SWITCH(left[physical], right[physical]);
        } else {
          const int32_t *right = (const int32_t *)right_data;
          HOST_COMPARE_SWITCH(left[physical], (int64_t)right[physical]);
        }
      } else {
        const int32_t *left = (const int32_t *)left_data;
        if (right_wide) {
          const int64_t *right = (const int64_t *)right_data;
          HOST_COMPARE_SWITCH((int64_t)left[physical], right[physical]);
        } else {
          const int32_t *right = (const int32_t *)right_data;
          HOST_COMPARE_SWITCH((int64_t)left[physical], (int64_t)right[physical]);
        }
      }
    }
    return;
  }
  default:
    return;
  }
}
