#include "aigen_rel_host.h"

#include <string.h>

#if defined(__SSE2__)
#include <emmintrin.h>
#endif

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

static inline int host_key_equal_inline(const char *left, uint32_t left_length,
                                        const char *right,
                                        uint32_t right_length) {
  if (left_length != right_length)
    return 0;
  if (left_length == 0)
    return 1;
  if (left_length == 1)
    return left[0] == right[0];
  if (left_length >= 8 && left_length <= 32) {
    uint64_t left_first, right_first;
    memcpy(&left_first, left, sizeof left_first);
    memcpy(&right_first, right, sizeof right_first);
    if (left_first != right_first)
      return 0;
    if (left_length == 8)
      return 1;
    uint64_t left_last, right_last;
    memcpy(&left_last, left + left_length - 8, sizeof left_last);
    memcpy(&right_last, right + right_length - 8, sizeof right_last);
    if (left_last != right_last)
      return 0;
    for (uint32_t index = 8; index + 8 < left_length; ++index)
      if (left[index] != right[index])
        return 0;
    return 1;
  }
  if (left_length >= 4 && left_length < 8) {
    uint32_t left_first, right_first;
    memcpy(&left_first, left, sizeof left_first);
    memcpy(&right_first, right, sizeof right_first);
    if (left_first != right_first)
      return 0;
    if (left_length == 4)
      return 1;
    uint32_t left_last, right_last;
    memcpy(&left_last, left + left_length - 4, sizeof left_last);
    memcpy(&right_last, right + right_length - 4, sizeof right_last);
    return left_last == right_last;
  }
  if (left_length < 4) {
    for (uint32_t index = 0; index < left_length; ++index)
      if (left[index] != right[index])
        return 0;
    return 1;
  }
  return memcmp(left, right, left_length) == 0;
}

static inline int host_affix_equal(const char *text, uint32_t length,
                                   const char *literal, uint32_t literal_length,
                                   int suffix) {
  if (length < literal_length)
    return 0;
  const char *start = suffix ? text + length - literal_length : text;
  if (literal_length <= 8) {
    for (uint32_t index = 0; index < literal_length; ++index)
      if (start[index] != literal[index])
        return 0;
    return 1;
  }
  return memcmp(start, literal, literal_length) == 0;
}

static int host_string_cmp_parts(const aigen_rel_plan *plan,
                                 const aigen_rel_node *schema, uint32_t index,
                                 uint32_t *column_out, uint32_t *op_out,
                                 const char **text_out, uint32_t *length_out,
                                 uint32_t *negate_out) {
  uint32_t current = index;
  uint32_t negate = 0;
  for (uint32_t depth = 0;
       depth < 8u && current < plan->expr_count &&
       plan->expr[current].kind == AIGEN_REL_EXPR_NOT;
       ++depth) {
    negate ^= 1u;
    uint32_t child = plan->expr[current].left;
    if (child >= plan->expr_count || child == current)
      return 0;
    current = child;
  }
  if (current >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[current];
  if (expr->kind == AIGEN_REL_EXPR_EQ || expr->kind == AIGEN_REL_EXPR_NE) {
    if (expr->left >= plan->expr_count || expr->right >= plan->expr_count)
      return 0;
    const aigen_rel_expr *left = &plan->expr[expr->left];
    const aigen_rel_expr *right = &plan->expr[expr->right];
    const aigen_rel_expr *column = NULL;
    const aigen_rel_expr *literal = NULL;
    if (left->kind == AIGEN_REL_EXPR_COLUMN &&
        right->kind == AIGEN_REL_EXPR_CONST_STR) {
      column = left;
      literal = right;
    } else if (left->kind == AIGEN_REL_EXPR_CONST_STR &&
               right->kind == AIGEN_REL_EXPR_COLUMN) {
      column = right;
      literal = left;
    } else {
      return 0;
    }
    if (column->column >= schema->out_count ||
        schema->out_types[column->column] != AIGEN_REL_TYPE_STR)
      return 0;
    *column_out = column->column;
    *op_out =
        expr->kind == AIGEN_REL_EXPR_NE ? AIGEN_REL_HOST_STR_NE
                                        : AIGEN_REL_HOST_STR_EQ;
    *text_out = literal->text ? literal->text : "";
    *length_out = literal->text_length;
    *negate_out = negate;
    return 1;
  }
  if (expr->kind == AIGEN_REL_EXPR_STR_STARTS ||
      expr->kind == AIGEN_REL_EXPR_STR_ENDS) {
    if (expr->left >= plan->expr_count || expr->right >= plan->expr_count)
      return 0;
    const aigen_rel_expr *column = &plan->expr[expr->left];
    const aigen_rel_expr *literal = &plan->expr[expr->right];
    if (column->kind != AIGEN_REL_EXPR_COLUMN ||
        column->column >= schema->out_count ||
        schema->out_types[column->column] != AIGEN_REL_TYPE_STR ||
        literal->kind != AIGEN_REL_EXPR_CONST_STR)
      return 0;
    *column_out = column->column;
    *op_out = expr->kind == AIGEN_REL_EXPR_STR_STARTS
                  ? AIGEN_REL_HOST_STR_STARTS
                  : AIGEN_REL_HOST_STR_ENDS;
    *text_out = literal->text ? literal->text : "";
    *length_out = literal->text_length;
    *negate_out = negate;
    return 1;
  }
  return 0;
}

static int host_extract_range(const aigen_rel_plan *plan,
                              const aigen_rel_node *schema, uint32_t index,
                              aigen_rel_host_range *out) {
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind != AIGEN_REL_EXPR_AND)
    return 0;
  aigen_rel_host_leaf left;
  aigen_rel_host_leaf right;
  if (!host_extract_leaf(plan, schema, expr->left, &left) ||
      !host_extract_leaf(plan, schema, expr->right, &right))
    return 0;
  if (left.right_is_column || right.right_is_column ||
      left.column != right.column || left.left_wide != right.left_wide)
    return 0;
  const aigen_rel_host_leaf *lower = NULL;
  const aigen_rel_host_leaf *upper = NULL;
  if ((left.cmp == AIGEN_REL_HOST_CMP_GE ||
       left.cmp == AIGEN_REL_HOST_CMP_GT) &&
      (right.cmp == AIGEN_REL_HOST_CMP_LE ||
       right.cmp == AIGEN_REL_HOST_CMP_LT)) {
    lower = &left;
    upper = &right;
  } else if ((right.cmp == AIGEN_REL_HOST_CMP_GE ||
              right.cmp == AIGEN_REL_HOST_CMP_GT) &&
             (left.cmp == AIGEN_REL_HOST_CMP_LE ||
              left.cmp == AIGEN_REL_HOST_CMP_LT)) {
    lower = &right;
    upper = &left;
  } else {
    return 0;
  }
  memset(out, 0, sizeof(*out));
  out->column = lower->column;
  out->left_wide = lower->left_wide;
  out->lower_inclusive = lower->cmp == AIGEN_REL_HOST_CMP_GE;
  out->upper_inclusive = upper->cmp == AIGEN_REL_HOST_CMP_LE;
  out->lower_bound = lower->constant;
  out->upper_bound = upper->constant;
  return 1;
}

static int host_conj_collect_string(const aigen_rel_plan *plan,
                                    const aigen_rel_node *schema,
                                    uint32_t index,
                                    aigen_rel_host_conj_string *out,
                                    uint32_t depth) {
  if (depth > 16u || index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_OR) {
    return host_conj_collect_string(plan, schema, expr->left, out, depth + 1u) &&
           host_conj_collect_string(plan, schema, expr->right, out,
                                    depth + 1u);
  }
  if (expr->kind != AIGEN_REL_EXPR_EQ || expr->left >= plan->expr_count ||
      expr->right >= plan->expr_count)
    return 0;
  const aigen_rel_expr *left = &plan->expr[expr->left];
  const aigen_rel_expr *right = &plan->expr[expr->right];
  const aigen_rel_expr *column = NULL;
  const aigen_rel_expr *literal = NULL;
  if (left->kind == AIGEN_REL_EXPR_COLUMN &&
      right->kind == AIGEN_REL_EXPR_CONST_STR) {
    column = left;
    literal = right;
  } else if (left->kind == AIGEN_REL_EXPR_CONST_STR &&
             right->kind == AIGEN_REL_EXPR_COLUMN) {
    column = right;
    literal = left;
  } else {
    return 0;
  }
  if (column->column >= schema->out_count ||
      schema->out_types[column->column] != AIGEN_REL_TYPE_STR)
    return 0;
  if (out->literal_count == 0)
    out->column = column->column;
  else if (out->column != column->column)
    return 0;
  if (out->literal_count >= AIGEN_REL_HOST_CONJ_MAX_LITERALS)
    return 0;
  uint32_t slot = out->literal_count++;
  out->text[slot] = literal->text ? literal->text : "";
  out->length[slot] = literal->text_length;
  out->head4[slot] = 0;
  if (literal->text_length == 4)
    memcpy(&out->head4[slot], out->text[slot], 4);
  return 1;
}

static int host_conj_compile_node(const aigen_rel_plan *plan,
                                  const aigen_rel_node *schema, uint32_t index,
                                  aigen_rel_host_filter *temp, uint32_t depth) {
  if (depth > 32u || index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_AND) {
    return host_conj_compile_node(plan, schema, expr->left, temp, depth + 1u) &&
           host_conj_compile_node(plan, schema, expr->right, temp,
                                  depth + 1u);
  }
  aigen_rel_host_conj_string str;
  memset(&str, 0, sizeof(str));
  if (host_conj_collect_string(plan, schema, index, &str, 0)) {
    if (str.literal_count == 0 ||
        temp->conj_string_count >= AIGEN_REL_HOST_CONJ_MAX_STRINGS)
      return 0;
    temp->conj_string[temp->conj_string_count++] = str;
    return 1;
  }
  aigen_rel_host_leaf leaf;
  if (!host_extract_leaf(plan, schema, index, &leaf))
    return 0;
  if (temp->conj_numeric_count >= AIGEN_REL_HOST_CONJ_MAX_NUMERIC)
    return 0;
  aigen_rel_host_conj_leaf *target =
      &temp->conj_numeric[temp->conj_numeric_count++];
  memset(target, 0, sizeof(*target));
  target->column = leaf.column;
  target->other_column = leaf.other_column;
  target->cmp = leaf.cmp;
  target->right_is_column = leaf.right_is_column;
  target->left_wide = leaf.left_wide;
  target->right_wide = leaf.right_wide;
  target->constant = leaf.constant;
  return 1;
}

static int host_conj_compile(const aigen_rel_plan *plan,
                             const aigen_rel_node *schema, uint32_t predicate,
                             aigen_rel_host_filter *filter) {
  aigen_rel_host_filter temp;
  memset(&temp, 0, sizeof(temp));
  if (!host_conj_compile_node(plan, schema, predicate, &temp, 0))
    return 0;
  uint32_t numeric = temp.conj_numeric_count;
  uint32_t strings = temp.conj_string_count;
  if (numeric + strings < 2u)
    return 0;
  filter->kind = AIGEN_REL_HOST_FILTER_CONJUNCTION;
  filter->conj_numeric_count = numeric;
  memcpy(filter->conj_numeric, temp.conj_numeric,
         numeric * sizeof(temp.conj_numeric[0]));
  filter->conj_string_count = strings;
  memcpy(filter->conj_string, temp.conj_string,
         strings * sizeof(temp.conj_string[0]));
  return 1;
}

static int host_expr_emit(const aigen_rel_plan *plan,
                          const aigen_rel_node *schema, uint32_t index,
                          aigen_rel_host_filter *filter, uint32_t depth) {
  if (depth > 32u || index >= plan->expr_count ||
      filter->expr_count >= AIGEN_REL_HOST_EXPR_MAX_OPS)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  aigen_rel_host_expr_op *op = &filter->expr[filter->expr_count];
  memset(op, 0, sizeof(*op));
  switch (expr->kind) {
  case AIGEN_REL_EXPR_COLUMN: {
    if (expr->column >= schema->out_count ||
        schema->out_types[expr->column] == AIGEN_REL_TYPE_STR)
      return 0;
    uint8_t wide = 0;
    if (!host_numeric_column(schema, expr->column, &wide))
      return 0;
    op->kind = wide ? AIGEN_REL_HOST_EXPR_I64 : AIGEN_REL_HOST_EXPR_I32;
    op->column = expr->column;
    filter->expr_count++;
    return 1;
  }
  case AIGEN_REL_EXPR_CONST_I64:
    op->kind = AIGEN_REL_HOST_EXPR_CONST_I64;
    op->constant = expr->value;
    filter->expr_count++;
    return 1;
  case AIGEN_REL_EXPR_ADD:
  case AIGEN_REL_EXPR_SUB:
  case AIGEN_REL_EXPR_MUL: {
    if (!host_expr_emit(plan, schema, expr->left, filter, depth + 1u) ||
        !host_expr_emit(plan, schema, expr->right, filter, depth + 1u) ||
        filter->expr_count >= AIGEN_REL_HOST_EXPR_MAX_OPS)
      return 0;
    aigen_rel_host_expr_op *bin = &filter->expr[filter->expr_count++];
    memset(bin, 0, sizeof(*bin));
    bin->kind = expr->kind == AIGEN_REL_EXPR_ADD
                    ? AIGEN_REL_HOST_EXPR_ADD
                    : expr->kind == AIGEN_REL_EXPR_SUB
                          ? AIGEN_REL_HOST_EXPR_SUB
                          : AIGEN_REL_HOST_EXPR_MUL;
    return 1;
  }
  case AIGEN_REL_EXPR_EQ:
  case AIGEN_REL_EXPR_NE:
  case AIGEN_REL_EXPR_LT:
  case AIGEN_REL_EXPR_LE:
  case AIGEN_REL_EXPR_GT:
  case AIGEN_REL_EXPR_GE: {
    if (!host_expr_emit(plan, schema, expr->left, filter, depth + 1u) ||
        !host_expr_emit(plan, schema, expr->right, filter, depth + 1u) ||
        filter->expr_count >= AIGEN_REL_HOST_EXPR_MAX_OPS)
      return 0;
    aigen_rel_host_expr_op *cmp = &filter->expr[filter->expr_count++];
    memset(cmp, 0, sizeof(*cmp));
    cmp->kind = expr->kind == AIGEN_REL_EXPR_EQ
                    ? AIGEN_REL_HOST_EXPR_EQ
                    : expr->kind == AIGEN_REL_EXPR_NE
                          ? AIGEN_REL_HOST_EXPR_NE
                          : expr->kind == AIGEN_REL_EXPR_LT
                                ? AIGEN_REL_HOST_EXPR_LT
                                : expr->kind == AIGEN_REL_EXPR_LE
                                      ? AIGEN_REL_HOST_EXPR_LE
                                      : expr->kind == AIGEN_REL_EXPR_GT
                                            ? AIGEN_REL_HOST_EXPR_GT
                                            : AIGEN_REL_HOST_EXPR_GE;
    return 1;
  }
  case AIGEN_REL_EXPR_AND:
  case AIGEN_REL_EXPR_OR: {
    if (!host_expr_emit(plan, schema, expr->left, filter, depth + 1u) ||
        !host_expr_emit(plan, schema, expr->right, filter, depth + 1u) ||
        filter->expr_count >= AIGEN_REL_HOST_EXPR_MAX_OPS)
      return 0;
    aigen_rel_host_expr_op *logic = &filter->expr[filter->expr_count++];
    memset(logic, 0, sizeof(*logic));
    logic->kind = expr->kind == AIGEN_REL_EXPR_AND ? AIGEN_REL_HOST_EXPR_AND
                                                    : AIGEN_REL_HOST_EXPR_OR;
    return 1;
  }
  case AIGEN_REL_EXPR_NOT: {
    if (!host_expr_emit(plan, schema, expr->left, filter, depth + 1u) ||
        filter->expr_count >= AIGEN_REL_HOST_EXPR_MAX_OPS)
      return 0;
    aigen_rel_host_expr_op *inv = &filter->expr[filter->expr_count++];
    memset(inv, 0, sizeof(*inv));
    inv->kind = AIGEN_REL_HOST_EXPR_NOT;
    return 1;
  }
  default:
    return 0;
  }
}

static int host_prefix_collect(const aigen_rel_plan *plan,
                               const aigen_rel_node *schema, uint32_t index,
                               aigen_rel_host_filter *filter, uint32_t depth) {
  if (depth > 16u || index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_OR)
    return host_prefix_collect(plan, schema, expr->left, filter, depth + 1u) &&
           host_prefix_collect(plan, schema, expr->right, filter, depth + 1u);
  if (expr->kind != AIGEN_REL_EXPR_STR_STARTS ||
      expr->left >= plan->expr_count || expr->right >= plan->expr_count)
    return 0;
  const aigen_rel_expr *column = &plan->expr[expr->left];
  const aigen_rel_expr *literal = &plan->expr[expr->right];
  if (column->kind != AIGEN_REL_EXPR_COLUMN ||
      column->column >= schema->out_count ||
      schema->out_types[column->column] != AIGEN_REL_TYPE_STR ||
      literal->kind != AIGEN_REL_EXPR_CONST_STR)
    return 0;
  if (filter->prefix_count == 0)
    filter->prefix_column = column->column;
  else if (filter->prefix_column != column->column)
    return 0;
  if (filter->prefix_count >= AIGEN_REL_HOST_CONJ_MAX_LITERALS)
    return 0;
  uint32_t slot = filter->prefix_count++;
  const char *text = literal->text ? literal->text : "";
  filter->prefix_text[slot] = text;
  filter->prefix_length[slot] = literal->text_length;
  uint32_t head = 0;
  if (literal->text_length <= 4u)
    memcpy(&head, text, literal->text_length);
  filter->prefix_head4[slot] = head;
  return 1;
}

static int host_prefix_filter_compile(const aigen_rel_plan *plan,
                                      const aigen_rel_node *schema,
                                      uint32_t predicate,
                                      aigen_rel_host_filter *filter) {
  filter->prefix_count = 0;
  if (!host_prefix_collect(plan, schema, predicate, filter, 0) ||
      filter->prefix_count == 0)
    return 0;
  filter->kind = AIGEN_REL_HOST_FILTER_PREFIX;
  return 1;
}

static int host_expr_filter_compile(const aigen_rel_plan *plan,
                                    const aigen_rel_node *schema,
                                    uint32_t predicate,
                                    aigen_rel_host_filter *filter) {
  filter->expr_count = 0;
  if (!host_expr_emit(plan, schema, predicate, filter, 0) ||
      filter->expr_count == 0 || filter->expr_count > 16u)
    return 0;
  filter->kind = AIGEN_REL_HOST_FILTER_EXPR;
  return 1;
}

static inline int host_expr_cmp_scalar(int64_t left, int64_t right,
                                       uint8_t kind) {
  switch (kind) {
  case AIGEN_REL_HOST_EXPR_EQ:
    return left == right;
  case AIGEN_REL_HOST_EXPR_NE:
    return left != right;
  case AIGEN_REL_HOST_EXPR_LT:
    return left < right;
  case AIGEN_REL_HOST_EXPR_LE:
    return left <= right;
  case AIGEN_REL_HOST_EXPR_GT:
    return left > right;
  default:
    return left >= right;
  }
}

static inline int host_expr_match_row(const aigen_rel_host_filter *filter,
                                      uint64_t row,
                                      const void *const *columns) {
  int64_t stack[17];
  uint32_t sp = 0;
  for (uint32_t index = 0; index < filter->expr_count; ++index) {
    const aigen_rel_host_expr_op *op = &filter->expr[index];
    switch ((aigen_rel_host_expr_op_kind)op->kind) {
    case AIGEN_REL_HOST_EXPR_I32:
      stack[sp++] = (int64_t)((const int32_t *)columns[op->column])[row];
      break;
    case AIGEN_REL_HOST_EXPR_I64:
      stack[sp++] = ((const int64_t *)columns[op->column])[row];
      break;
    case AIGEN_REL_HOST_EXPR_CONST_I64:
      stack[sp++] = op->constant;
      break;
    case AIGEN_REL_HOST_EXPR_ADD:
    case AIGEN_REL_HOST_EXPR_SUB:
    case AIGEN_REL_HOST_EXPR_MUL: {
      int64_t right = stack[sp - 1];
      int64_t left = stack[sp - 2];
      int64_t value;
      if (op->kind == AIGEN_REL_HOST_EXPR_ADD)
        value = (int64_t)((uint64_t)left + (uint64_t)right);
      else if (op->kind == AIGEN_REL_HOST_EXPR_SUB)
        value = (int64_t)((uint64_t)left - (uint64_t)right);
      else
        value = (int64_t)((uint64_t)left * (uint64_t)right);
      sp--;
      stack[sp - 1] = value;
      break;
    }
    case AIGEN_REL_HOST_EXPR_EQ:
    case AIGEN_REL_HOST_EXPR_NE:
    case AIGEN_REL_HOST_EXPR_LT:
    case AIGEN_REL_HOST_EXPR_LE:
    case AIGEN_REL_HOST_EXPR_GT:
    case AIGEN_REL_HOST_EXPR_GE: {
      int64_t right = stack[sp - 1];
      int64_t left = stack[sp - 2];
      sp--;
      stack[sp - 1] = (int64_t)host_expr_cmp_scalar(left, right, op->kind);
      break;
    }
    case AIGEN_REL_HOST_EXPR_AND: {
      int64_t right = stack[sp - 1] != 0;
      int64_t left = stack[sp - 2] != 0;
      sp--;
      stack[sp - 1] = left && right;
      break;
    }
    case AIGEN_REL_HOST_EXPR_OR: {
      int64_t right = stack[sp - 1] != 0;
      int64_t left = stack[sp - 2] != 0;
      sp--;
      stack[sp - 1] = left || right;
      break;
    }
    case AIGEN_REL_HOST_EXPR_NOT:
      stack[sp - 1] = stack[sp - 1] == 0;
      break;
    }
  }
  return stack[0] != 0;
}

typedef struct {
  uint32_t count;
  aigen_rel_host_dnf_branch branch[AIGEN_REL_HOST_DNF_MAX_BRANCHES];
} host_dnf_doc;

static aigen_rel_host_cmp host_dnf_invert_cmp(aigen_rel_host_cmp cmp) {
  static const uint8_t inverted[6] = {1, 0, 5, 4, 3, 2};
  return (aigen_rel_host_cmp)inverted[(uint32_t)cmp];
}

static int host_dnf_merge_branches(const aigen_rel_host_dnf_branch *left,
                                   const aigen_rel_host_dnf_branch *right,
                                   aigen_rel_host_dnf_branch *out) {
  if (left->in_count + right->in_count > AIGEN_REL_HOST_DNF_MAX_NUMERIC ||
      left->numeric_count + right->numeric_count >
          AIGEN_REL_HOST_DNF_MAX_NUMERIC ||
      left->string_count + right->string_count >
          AIGEN_REL_HOST_DNF_MAX_STRINGS ||
      left->like_count + right->like_count > AIGEN_REL_HOST_DNF_MAX_LIKES)
    return 0;
  *out = *left;
  if (right->in_count != 0) {
    memcpy(out->in + out->in_count, right->in,
           right->in_count * sizeof(right->in[0]));
    out->in_count += right->in_count;
  }
  if (right->numeric_count != 0) {
    memcpy(out->numeric + out->numeric_count, right->numeric,
           right->numeric_count * sizeof(right->numeric[0]));
    out->numeric_count += right->numeric_count;
  }
  if (right->string_count != 0) {
    memcpy(out->strings + out->string_count, right->strings,
           right->string_count * sizeof(right->strings[0]));
    out->string_count += right->string_count;
  }
  if (right->like_count != 0) {
    memcpy(out->likes + out->like_count, right->likes,
           right->like_count * sizeof(right->likes[0]));
    out->like_count += right->like_count;
  }
  return 1;
}

static int host_dnf_collect_numeric_in(const aigen_rel_plan *plan,
                                       const aigen_rel_node *schema,
                                       uint32_t index,
                                       aigen_rel_host_dnf_in *in,
                                       uint32_t depth) {
  if (depth > 16u || index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_OR)
    return host_dnf_collect_numeric_in(plan, schema, expr->left, in,
                                       depth + 1u) &&
           host_dnf_collect_numeric_in(plan, schema, expr->right, in,
                                       depth + 1u);
  if (expr->kind != AIGEN_REL_EXPR_EQ)
    return 0;
  aigen_rel_host_leaf leaf;
  if (!host_extract_leaf(plan, schema, index, &leaf) || leaf.right_is_column ||
      leaf.cmp != AIGEN_REL_HOST_CMP_EQ)
    return 0;
  if (in->value_count == 0) {
    in->column = leaf.column;
    in->wide = leaf.left_wide;
  } else if (in->column != leaf.column || in->wide != leaf.left_wide) {
    return 0;
  }
  if (in->value_count >= AIGEN_REL_HOST_CONJ_MAX_LITERALS)
    return 0;
  in->values[in->value_count++] = leaf.constant;
  return 1;
}

static int host_dnf_from_conj_string(const aigen_rel_host_conj_string *str,
                                     host_dnf_doc *out) {
  if (str->literal_count == 0)
    return 0;
  for (uint32_t slot = 0; slot < str->literal_count; ++slot)
    if (str->length[slot] > 24u)
      return 0;
  memset(out, 0, sizeof(*out));
  out->count = 1;
  aigen_rel_host_dnf_string *term = &out->branch[0].strings[0];
  term->column = str->column;
  term->literal_count = str->literal_count;
  for (uint32_t slot = 0; slot < str->literal_count; ++slot) {
    term->text[slot] = str->text[slot];
    term->length[slot] = str->length[slot];
  }
  out->branch[0].string_count = 1;
  return 1;
}

static int host_dnf_doc_string(const aigen_rel_plan *plan,
                               const aigen_rel_node *schema, uint32_t left_index,
                               uint32_t right_index, uint8_t negate,
                               host_dnf_doc *out) {
  if (left_index >= plan->expr_count || right_index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *left = &plan->expr[left_index];
  const aigen_rel_expr *right = &plan->expr[right_index];
  const aigen_rel_expr *column = NULL;
  const aigen_rel_expr *literal = NULL;
  if (left->kind == AIGEN_REL_EXPR_COLUMN &&
      right->kind == AIGEN_REL_EXPR_CONST_STR) {
    column = left;
    literal = right;
  } else if (right->kind == AIGEN_REL_EXPR_COLUMN &&
             left->kind == AIGEN_REL_EXPR_CONST_STR) {
    column = right;
    literal = left;
  } else {
    return 0;
  }
  if (column->column >= schema->out_count ||
      schema->out_types[column->column] != AIGEN_REL_TYPE_STR ||
      literal->text_length > 24u)
    return 0;
  memset(out, 0, sizeof(*out));
  out->count = 1;
  aigen_rel_host_dnf_string *term = &out->branch[0].strings[0];
  term->column = column->column;
  term->literal_count = 1;
  term->text[0] = literal->text ? literal->text : "";
  term->length[0] = literal->text_length;
  term->negate = negate;
  out->branch[0].string_count = 1;
  return 1;
}

static int host_dnf_doc_like(const aigen_rel_plan *plan,
                             const aigen_rel_node *schema, uint32_t index,
                             uint32_t negate, host_dnf_doc *out) {
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind != AIGEN_REL_EXPR_STR_LIKE || expr->left >= plan->expr_count ||
      expr->right >= plan->expr_count)
    return 0;
  const aigen_rel_expr *column = &plan->expr[expr->left];
  const aigen_rel_expr *literal = &plan->expr[expr->right];
  if (column->kind != AIGEN_REL_EXPR_COLUMN ||
      column->column >= schema->out_count ||
      schema->out_types[column->column] != AIGEN_REL_TYPE_STR ||
      literal->kind != AIGEN_REL_EXPR_CONST_STR)
    return 0;
  memset(out, 0, sizeof(*out));
  out->count = 1;
  aigen_rel_host_dnf_like *like = &out->branch[0].likes[0];
  like->column = column->column;
  like->negate = negate;
  like->pattern = literal->text ? literal->text : "";
  like->pattern_length = literal->text_length;
  aigen_rel_like_compile_pattern(like->pattern, like->pattern_length,
                                 &like->program);
  if ((like->program.flags & AIGEN_REL_LIKE_ANCHORED_START) &&
      !(like->program.flags & (AIGEN_REL_LIKE_FALLBACK |
                               AIGEN_REL_LIKE_EXACT |
                               AIGEN_REL_LIKE_ANCHORED_END)) &&
      like->program.segment_count == 1u &&
      like->program.offset[0] == 0u)
    like->prefix_length = like->program.length[0];
  out->branch[0].like_count = 1;
  return 1;
}

static int host_dnf_build(const aigen_rel_plan *plan,
                          const aigen_rel_node *schema, uint32_t index,
                          host_dnf_doc *out, uint32_t depth) {
  if (depth > 32u || index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_AND) {
    host_dnf_doc left;
    host_dnf_doc right;
    memset(&left, 0, sizeof(left));
    memset(&right, 0, sizeof(right));
    if (!host_dnf_build(plan, schema, expr->left, &left, depth + 1u) ||
        !host_dnf_build(plan, schema, expr->right, &right, depth + 1u))
      return 0;
    if (left.count == 0 || right.count == 0 ||
        left.count > AIGEN_REL_HOST_DNF_MAX_BRANCHES / right.count)
      return 0;
    memset(out, 0, sizeof(*out));
    for (uint32_t l = 0; l < left.count; ++l)
      for (uint32_t r = 0; r < right.count; ++r)
        if (!host_dnf_merge_branches(&left.branch[l], &right.branch[r],
                                     &out->branch[out->count]))
          return 0;
        else
          out->count++;
    return 1;
  }
  if (expr->kind == AIGEN_REL_EXPR_OR) {
    aigen_rel_host_conj_string str;
    memset(&str, 0, sizeof(str));
    if (host_conj_collect_string(plan, schema, index, &str, 0))
      return host_dnf_from_conj_string(&str, out);
    aigen_rel_host_dnf_in in;
    memset(&in, 0, sizeof(in));
    if (host_dnf_collect_numeric_in(plan, schema, index, &in, 0) &&
        in.value_count > 0) {
      memset(out, 0, sizeof(*out));
      out->count = 1;
      out->branch[0].in[0] = in;
      out->branch[0].in_count = 1;
      return 1;
    }
    host_dnf_doc left;
    host_dnf_doc right;
    memset(&left, 0, sizeof(left));
    memset(&right, 0, sizeof(right));
    if (!host_dnf_build(plan, schema, expr->left, &left, depth + 1u) ||
        !host_dnf_build(plan, schema, expr->right, &right, depth + 1u))
      return 0;
    if (left.count + right.count > AIGEN_REL_HOST_DNF_MAX_BRANCHES)
      return 0;
    memset(out, 0, sizeof(*out));
    for (uint32_t slot = 0; slot < left.count; ++slot)
      out->branch[out->count++] = left.branch[slot];
    for (uint32_t slot = 0; slot < right.count; ++slot)
      out->branch[out->count++] = right.branch[slot];
    return 1;
  }
  if (expr->kind == AIGEN_REL_EXPR_NOT) {
    uint32_t child = expr->left;
    if (child >= plan->expr_count)
      return 0;
    if (plan->expr[child].kind == AIGEN_REL_EXPR_NOT) {
      uint32_t inner = plan->expr[child].left;
      if (inner >= plan->expr_count)
        return 0;
      return host_dnf_build(plan, schema, inner, out, depth + 1u);
    }
    const aigen_rel_expr *leaf_expr = &plan->expr[child];
    if (leaf_expr->kind == AIGEN_REL_EXPR_STR_LIKE)
      return host_dnf_doc_like(plan, schema, child, 1, out);
    if (leaf_expr->kind == AIGEN_REL_EXPR_EQ ||
        leaf_expr->kind == AIGEN_REL_EXPR_NE)
      return host_dnf_doc_string(
          plan, schema, leaf_expr->left, leaf_expr->right,
          leaf_expr->kind == AIGEN_REL_EXPR_NE ? 0 : 1, out);
    aigen_rel_host_leaf leaf;
    if (!host_extract_leaf(plan, schema, child, &leaf))
      return 0;
    leaf.cmp = host_dnf_invert_cmp(leaf.cmp);
    memset(out, 0, sizeof(*out));
    out->count = 1;
    aigen_rel_host_conj_leaf *target = &out->branch[0].numeric[0];
    target->column = leaf.column;
    target->other_column = leaf.other_column;
    target->cmp = leaf.cmp;
    target->right_is_column = leaf.right_is_column;
    target->left_wide = leaf.left_wide;
    target->right_wide = leaf.right_wide;
    target->constant = leaf.constant;
    out->branch[0].numeric_count = 1;
    return 1;
  }
  if (expr->kind == AIGEN_REL_EXPR_NE) {
    if (host_dnf_doc_string(plan, schema, expr->left, expr->right, 1, out))
      return 1;
  }
  if (expr->kind == AIGEN_REL_EXPR_STR_LIKE)
    return host_dnf_doc_like(plan, schema, index, 0, out);
  aigen_rel_host_conj_string str;
  memset(&str, 0, sizeof(str));
  if (host_conj_collect_string(plan, schema, index, &str, 0))
    return host_dnf_from_conj_string(&str, out);
  aigen_rel_host_leaf leaf;
  if (!host_extract_leaf(plan, schema, index, &leaf))
    return 0;
  memset(out, 0, sizeof(*out));
  out->count = 1;
  aigen_rel_host_conj_leaf *target = &out->branch[0].numeric[0];
  target->column = leaf.column;
  target->other_column = leaf.other_column;
  target->cmp = leaf.cmp;
  target->right_is_column = leaf.right_is_column;
  target->left_wide = leaf.left_wide;
  target->right_wide = leaf.right_wide;
  target->constant = leaf.constant;
  out->branch[0].numeric_count = 1;
  return 1;
}

static int host_dnf_compile(const aigen_rel_plan *plan,
                            const aigen_rel_node *schema, uint32_t predicate,
                            aigen_rel_host_filter *filter) {
  host_dnf_doc doc;
  memset(&doc, 0, sizeof(doc));
  if (!host_dnf_build(plan, schema, predicate, &doc, 0) || doc.count == 0 ||
      doc.count > AIGEN_REL_HOST_DNF_MAX_BRANCHES)
    return 0;
  filter->dnf_branch_count = doc.count;
  memcpy(filter->dnf, doc.branch, doc.count * sizeof(doc.branch[0]));
  for (uint32_t branch = 0; branch < doc.count; ++branch) {
    aigen_rel_host_dnf_branch *dst = &filter->dnf[branch];
    for (uint32_t in_index = 0; in_index < dst->in_count; ++in_index) {
      aigen_rel_host_dnf_in *in = &dst->in[in_index];
      if (in->value_count == 0)
        continue;
      int64_t low = in->values[0];
      int64_t high = in->values[0];
      for (uint32_t slot = 1; slot < in->value_count; ++slot) {
        if (in->values[slot] < low)
          low = in->values[slot];
        if (in->values[slot] > high)
          high = in->values[slot];
      }
      if ((uint64_t)high - (uint64_t)low < 64u) {
        in->bit_base = low;
        in->bits = 0;
        for (uint32_t slot = 0; slot < in->value_count; ++slot)
          in->bits |= UINT64_C(1) << (uint32_t)(in->values[slot] - low);
        in->has_bits = 1;
      }
    }
  }
  filter->kind = AIGEN_REL_HOST_FILTER_DNF;
  return 1;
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
  if (host_extract_leaf(plan, schema, predicate, &leaf)) {
    filter->kind = AIGEN_REL_HOST_FILTER_COMPARE;
    filter->leaf = leaf;
    return 1;
  }
  uint32_t column = 0, op = 0, str_negate = 0;
  const char *text = NULL;
  uint32_t length = 0;
  if (host_string_cmp_parts(plan, schema, predicate, &column, &op, &text,
                            &length, &str_negate)) {
    filter->kind = AIGEN_REL_HOST_FILTER_STR_CMP;
    filter->str_column = column;
    filter->str_op = op;
    filter->str_negate = str_negate;
    filter->str_text = text;
    filter->str_length = length;
    return 1;
  }
  if (host_extract_range(plan, schema, predicate, &filter->range)) {
    filter->kind = AIGEN_REL_HOST_FILTER_RANGE;
    return 1;
  }
  if (host_conj_compile(plan, schema, predicate, filter))
    return 1;
  if (host_prefix_filter_compile(plan, schema, predicate, filter))
    return 1;
  if (host_expr_filter_compile(plan, schema, predicate, filter))
    return 1;
  return host_dnf_compile(plan, schema, predicate, filter);
}

int aigen_rel_host_filter_vector_compare(const aigen_rel_host_filter *filter) {
#if defined(__SSE2__)
  if (filter && filter->kind == AIGEN_REL_HOST_FILTER_CONJUNCTION)
    return 1;
  if (!filter || filter->kind != AIGEN_REL_HOST_FILTER_COMPARE)
    return 0;
  const aigen_rel_host_leaf *leaf = &filter->leaf;
  if (leaf->left_wide)
    return 0;
  if (leaf->right_is_column)
    return leaf->right_wide == 0;
  return leaf->constant >= INT32_MIN && leaf->constant <= INT32_MAX;
#else
  (void)filter;
  return 0;
#endif
}

#if defined(__SSE2__)
static inline int host_compare_scalar_match(int64_t left, int64_t right,
                                            uint32_t cmp) {
  switch (cmp) {
  case AIGEN_REL_HOST_CMP_EQ:
    return left == right;
  case AIGEN_REL_HOST_CMP_NE:
    return left != right;
  case AIGEN_REL_HOST_CMP_LT:
    return left < right;
  case AIGEN_REL_HOST_CMP_LE:
    return left <= right;
  case AIGEN_REL_HOST_CMP_GT:
    return left > right;
  default:
    return left >= right;
  }
}

static uint64_t host_compare_sse2_int32(const int32_t *left,
                                        const int32_t *right,
                                        int right_is_column, int32_t constant,
                                        uint32_t cmp, uint64_t rows,
                                        uint64_t *output_sel) {
  __m128i ones = _mm_set1_epi32(-1);
  __m128i vright = _mm_set1_epi32(constant);
  (void)ones;
  uint64_t selected = 0;
  uint64_t row = 0;
#define HOST_VECTOR_SCAN(MASK_EXPR)                                           \
  for (; row + 4u <= rows; row += 4u) {                                      \
    __m128i lv = _mm_loadu_si128((const __m128i *)(left + row));             \
    __m128i rv;                                                              \
    if (right_is_column)                                                     \
      rv = _mm_loadu_si128((const __m128i *)(right + row));                  \
    else                                                                     \
      rv = vright;                                                           \
    __m128i mask = (MASK_EXPR);                                              \
    uint32_t bits = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(mask));       \
    output_sel[selected] = row;                                              \
    selected += (uint64_t)(bits & 1u);                                       \
    output_sel[selected] = row + 1u;                                         \
    selected += (uint64_t)((bits >> 1) & 1u);                                \
    output_sel[selected] = row + 2u;                                         \
    selected += (uint64_t)((bits >> 2) & 1u);                                \
    output_sel[selected] = row + 3u;                                         \
    selected += (uint64_t)((bits >> 3) & 1u);                                \
  }
  switch (cmp) {
  case AIGEN_REL_HOST_CMP_EQ:
    HOST_VECTOR_SCAN(_mm_cmpeq_epi32(lv, rv));
    break;
  case AIGEN_REL_HOST_CMP_NE:
    HOST_VECTOR_SCAN(_mm_xor_si128(_mm_cmpeq_epi32(lv, rv), ones));
    break;
  case AIGEN_REL_HOST_CMP_LT:
    HOST_VECTOR_SCAN(_mm_cmpgt_epi32(rv, lv));
    break;
  case AIGEN_REL_HOST_CMP_LE:
    HOST_VECTOR_SCAN(_mm_xor_si128(_mm_cmpgt_epi32(lv, rv), ones));
    break;
  case AIGEN_REL_HOST_CMP_GT:
    HOST_VECTOR_SCAN(_mm_cmpgt_epi32(lv, rv));
    break;
  default:
    HOST_VECTOR_SCAN(_mm_xor_si128(_mm_cmpgt_epi32(rv, lv), ones));
    break;
  }
#undef HOST_VECTOR_SCAN
  for (; row < rows; ++row) {
    int64_t l = (int64_t)left[row];
    int64_t r = right_is_column ? (int64_t)right[row] : (int64_t)constant;
    if (host_compare_scalar_match(l, r, cmp))
      output_sel[selected++] = row;
  }
  return selected;
}
#endif

#define HOST_RANGE_FILTER_LOOP(TYPE, LO_OP, HI_OP)                           \
  do {                                                                       \
    const TYPE *values = (const TYPE *)range_data;                           \
    uint64_t selected = 0;                                                   \
    if (!input_sel) {                                                        \
      for (uint64_t row = 0; row < rows; ++row) {                            \
        int64_t value = (int64_t)values[row];                                \
        int keep = value LO_OP lower_bound && value HI_OP upper_bound;       \
        output_sel[selected] = row;                                          \
        selected += (uint64_t)(keep != 0);                                   \
      }                                                                      \
    } else {                                                                 \
      for (uint64_t row = 0; row < rows; ++row) {                            \
        uint64_t physical = input_sel[row];                                  \
        int64_t value = (int64_t)values[physical];                           \
        int keep = value LO_OP lower_bound && value HI_OP upper_bound;       \
        output_sel[selected] = physical;                                     \
        selected += (uint64_t)(keep != 0);                                   \
      }                                                                      \
    }                                                                        \
    *out_rows = selected;                                                    \
  } while (0)

#if defined(__SSE2__)
#define HOST_RANGE_FILTER_SSE2(LO_OP, HI_OP, LO_MASK, HI_MASK)               \
  do {                                                                       \
    const int32_t *values32 = (const int32_t *)range_data;                   \
    int64_t selected = 0;                                                    \
    __m128i vlo = _mm_set1_epi32((int32_t)lower_bound);                      \
    __m128i vhi = _mm_set1_epi32((int32_t)upper_bound);                      \
    __m128i ones = _mm_set1_epi32(-1);                                       \
    (void)ones;                                                              \
    uint64_t row = 0;                                                        \
    for (; row + 4u <= rows; row += 4u) {                                    \
      __m128i values =                                                       \
          _mm_loadu_si128((const __m128i *)(values32 + row));                \
      __m128i lo_mask = (LO_MASK);                                           \
      __m128i hi_mask = (HI_MASK);                                           \
      __m128i mask = _mm_and_si128(lo_mask, hi_mask);                        \
      uint32_t bits = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(mask));     \
      output_sel[selected] = row;                                            \
      selected += (uint64_t)(bits & 1u);                                     \
      output_sel[selected] = row + 1u;                                       \
      selected += (uint64_t)((bits >> 1) & 1u);                              \
      output_sel[selected] = row + 2u;                                       \
      selected += (uint64_t)((bits >> 2) & 1u);                              \
      output_sel[selected] = row + 3u;                                       \
      selected += (uint64_t)((bits >> 3) & 1u);                              \
    }                                                                        \
    for (; row < rows; ++row) {                                              \
      int64_t value = (int64_t)values32[row];                                \
      if (value LO_OP lower_bound && value HI_OP upper_bound)                \
        output_sel[selected++] = row;                                        \
    }                                                                        \
    *out_rows = selected;                                                    \
  } while (0)

#define HOST_RANGE_FILTER_DISPATCH(LO_OP, HI_OP, LO_MASK, HI_MASK)           \
  do {                                                                       \
    if (wide) {                                                              \
      HOST_RANGE_FILTER_LOOP(int64_t, LO_OP, HI_OP);                         \
    } else if (!input_sel && lower_bound >= INT32_MIN &&                     \
               lower_bound <= INT32_MAX && upper_bound >= INT32_MIN &&       \
               upper_bound <= INT32_MAX) {                                   \
      HOST_RANGE_FILTER_SSE2(LO_OP, HI_OP, LO_MASK, HI_MASK);                \
    } else {                                                                 \
      HOST_RANGE_FILTER_LOOP(int32_t, LO_OP, HI_OP);                         \
    }                                                                        \
  } while (0)
#else
#define HOST_RANGE_FILTER_DISPATCH(LO_OP, HI_OP, LO_MASK, HI_MASK)           \
  do {                                                                       \
    if (wide) {                                                              \
      HOST_RANGE_FILTER_LOOP(int64_t, LO_OP, HI_OP);                         \
    } else {                                                                 \
      HOST_RANGE_FILTER_LOOP(int32_t, LO_OP, HI_OP);                         \
    }                                                                        \
  } while (0)
#endif

#define HOST_COMPARE_LOOP(LOAD_LEFT, LOAD_RIGHT, OP)                          \
  do {                                                                        \
    uint64_t selected = 0;                                                     \
    if (!input_sel) {                                                          \
      for (uint64_t row = 0; row < rows; ++row) {                              \
        uint64_t physical = row;                                               \
        int keep = (LOAD_LEFT) OP (LOAD_RIGHT);                                \
        output_sel[selected] = physical;                                       \
        selected += (uint64_t)(keep != 0);                                     \
      }                                                                        \
    } else {                                                                   \
      for (uint64_t row = 0; row < rows; ++row) {                              \
        uint64_t physical = input_sel[row];                                    \
        int keep = (LOAD_LEFT) OP (LOAD_RIGHT);                                \
        output_sel[selected] = physical;                                       \
        selected += (uint64_t)(keep != 0);                                     \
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

typedef struct {
  uint32_t count;
  uint32_t mode;
  uint32_t lengths[8];
  uint64_t mask0[8];
  uint64_t value0[8];
  uint64_t mask1[8];
  uint64_t value1[8];
  uint64_t mask2[8];
  uint64_t value2[8];
  uint32_t offset1[8];
  uint32_t offset2[8];
} host_string_pack;

static inline uint64_t host_pack_bytes(const char *text, uint32_t count) {
  uint64_t value = 0;
  for (uint32_t byte_index = 0; byte_index < count; ++byte_index)
    value |= (uint64_t)(unsigned char)text[byte_index] << (8u * byte_index);
  return value;
}

static void host_string_pack_prepare(host_string_pack *pack,
                                     const char *const *texts,
                                     const uint32_t *lengths,
                                     uint32_t count) {
  memset(pack, 0, sizeof(*pack));
  pack->count = count;
  int all_small = 1;
  for (uint32_t literal = 0; literal < count && literal < 8u; ++literal) {
    uint32_t length = lengths[literal];
    pack->lengths[literal] = length;
    if (length > 8u)
      all_small = 0;
    uint32_t first = length < 8u ? length : 8u;
    pack->value0[literal] = host_pack_bytes(texts[literal], first);
    pack->mask0[literal] =
        first == 8u ? ~UINT64_C(0)
                    : ((UINT64_C(1) << (first * 8u)) - 1u);
    if (length > 8u) {
      pack->mask2[literal] = ~UINT64_C(0);
      pack->offset2[literal] = length - 8u;
      pack->value2[literal] = host_pack_bytes(texts[literal] + length - 8u, 8u);
      if (length >= 17u) {
        pack->mask1[literal] = ~UINT64_C(0);
        pack->offset1[literal] = 8u;
        pack->value1[literal] = host_pack_bytes(texts[literal] + 8u, 8u);
      }
    }
  }
  pack->mode = all_small ? 1u : 2u;
}

static inline int host_string_pack_match(const host_string_pack *pack,
                                         const aigen_raw_slice *slices,
                                         const char *base, uint64_t row) {
  aigen_raw_slice slice = slices[row];
  uint32_t length = slice.length;
  const char *text = base + slice.offset;
  uint32_t count = pack->count;
  if (pack->mode == 1u) {
    uint64_t word = 0;
    memcpy(&word, text, sizeof(word));
    uint64_t matched = 0;
    for (uint32_t literal = 0; literal < count; ++literal)
      matched |= (uint64_t)(length == pack->lengths[literal]) &
                 (uint64_t)((word & pack->mask0[literal]) ==
                            pack->value0[literal]);
    return (int)matched;
  }
  if (pack->mode == 2u) {
    uint64_t matched = 0;
    for (uint32_t literal = 0; literal < count; ++literal) {
      uint64_t word0 = 0, word1 = 0, word2 = 0;
      memcpy(&word0, text, sizeof(word0));
      memcpy(&word1, text + pack->offset1[literal], sizeof(word1));
      memcpy(&word2, text + pack->offset2[literal], sizeof(word2));
      uint64_t equal = (uint64_t)(length == pack->lengths[literal]);
      equal &= (uint64_t)((word0 & pack->mask0[literal]) ==
                          pack->value0[literal]);
      equal &= (uint64_t)((word1 & pack->mask1[literal]) ==
                          pack->value1[literal]);
      equal &= (uint64_t)((word2 & pack->mask2[literal]) ==
                          pack->value2[literal]);
      matched |= equal;
    }
    return (int)matched;
  }
  return 0;
}

static __attribute__((noinline)) uint64_t host_conj_string_term_filter(
    const aigen_rel_host_conj_string *term, uint64_t count,
    const void *const *columns, const char *const *bases,
    const uint64_t *input_sel, uint64_t *output_sel) {
  const aigen_raw_slice *slices =
      (const aigen_raw_slice *)columns[term->column];
  const char *base = bases[term->column];
  host_string_pack pack;
  host_string_pack_prepare(&pack, term->text, term->length,
                           term->literal_count);
  uint64_t written = 0;
#define HOST_CONJ_STRING_ROW(PHYSICAL)                                          \
  do {                                                                          \
    uint64_t physical = (PHYSICAL);                                             \
    int matched = host_string_pack_match(&pack, slices, base, physical);        \
    output_sel[written] = physical;                                             \
    written += (uint64_t)matched;                                               \
  } while (0)
  if (pack.mode == 1u && pack.count <= 2u) {
    uint64_t mask0 = pack.mask0[0];
    uint64_t value0 = pack.value0[0];
    uint32_t length0 = pack.lengths[0];
    if (pack.count == 1u) {
      if (input_sel) {
        for (uint64_t row = 0; row < count; ++row) {
          uint64_t physical = input_sel[row];
          aigen_raw_slice slice = slices[physical];
          uint64_t word = 0;
          memcpy(&word, base + slice.offset, sizeof(word));
          int matched =
              (int)((uint64_t)(slice.length == length0) &
                    (uint64_t)((word & mask0) == value0));
          output_sel[written] = physical;
          written += (uint64_t)matched;
        }
      } else {
        for (uint64_t row = 0; row < count; ++row) {
          aigen_raw_slice slice = slices[row];
          uint64_t word = 0;
          memcpy(&word, base + slice.offset, sizeof(word));
          int matched =
              (int)((uint64_t)(slice.length == length0) &
                    (uint64_t)((word & mask0) == value0));
          output_sel[written] = row;
          written += (uint64_t)matched;
        }
      }
      return written;
    }
    uint64_t mask1 = pack.mask0[1];
    uint64_t value1 = pack.value0[1];
    uint32_t length1 = pack.lengths[1];
    if (input_sel) {
      for (uint64_t row = 0; row < count; ++row) {
        uint64_t physical = input_sel[row];
        aigen_raw_slice slice = slices[physical];
        uint64_t word = 0;
        memcpy(&word, base + slice.offset, sizeof(word));
        int matched =
            (int)(((uint64_t)(slice.length == length0) &
                   (uint64_t)((word & mask0) == value0)) |
                  ((uint64_t)(slice.length == length1) &
                   (uint64_t)((word & mask1) == value1)));
        output_sel[written] = physical;
        written += (uint64_t)matched;
      }
    } else {
      for (uint64_t row = 0; row < count; ++row) {
        aigen_raw_slice slice = slices[row];
        uint64_t word = 0;
        memcpy(&word, base + slice.offset, sizeof(word));
        int matched =
            (int)(((uint64_t)(slice.length == length0) &
                   (uint64_t)((word & mask0) == value0)) |
                  ((uint64_t)(slice.length == length1) &
                   (uint64_t)((word & mask1) == value1)));
        output_sel[written] = row;
        written += (uint64_t)matched;
      }
    }
    return written;
  }
  if (pack.mode == 2u && pack.count == 1u) {
    uint32_t length0 = pack.lengths[0];
    uint64_t mask0 = pack.mask0[0];
    uint64_t value0 = pack.value0[0];
    uint64_t mask1 = pack.mask1[0];
    uint64_t value1 = pack.value1[0];
    uint32_t offset1 = pack.offset1[0];
    uint64_t mask2 = pack.mask2[0];
    uint64_t value2 = pack.value2[0];
    uint32_t offset2 = pack.offset2[0];
    if (input_sel) {
      for (uint64_t row = 0; row < count; ++row) {
        uint64_t physical = input_sel[row];
        aigen_raw_slice slice = slices[physical];
        const char *text = base + slice.offset;
        uint64_t word0 = 0, word1 = 0, word2 = 0;
        memcpy(&word0, text, sizeof(word0));
        memcpy(&word1, text + offset1, sizeof(word1));
        memcpy(&word2, text + offset2, sizeof(word2));
        int matched = (int)(
            (uint64_t)(slice.length == length0) &
            (uint64_t)((word0 & mask0) == value0) &
            (uint64_t)((word1 & mask1) == value1) &
            (uint64_t)((word2 & mask2) == value2));
        output_sel[written] = physical;
        written += (uint64_t)matched;
      }
    } else {
      for (uint64_t row = 0; row < count; ++row) {
        aigen_raw_slice slice = slices[row];
        const char *text = base + slice.offset;
        uint64_t word0 = 0, word1 = 0, word2 = 0;
        memcpy(&word0, text, sizeof(word0));
        memcpy(&word1, text + offset1, sizeof(word1));
        memcpy(&word2, text + offset2, sizeof(word2));
        int matched = (int)(
            (uint64_t)(slice.length == length0) &
            (uint64_t)((word0 & mask0) == value0) &
            (uint64_t)((word1 & mask1) == value1) &
            (uint64_t)((word2 & mask2) == value2));
        output_sel[written] = row;
        written += (uint64_t)matched;
      }
    }
    return written;
  }
  if (input_sel) {
    for (uint64_t row = 0; row < count; ++row)
      HOST_CONJ_STRING_ROW(input_sel[row]);
  } else {
    for (uint64_t row = 0; row < count; ++row)
      HOST_CONJ_STRING_ROW(row);
  }
#undef HOST_CONJ_STRING_ROW
  return written;
}

static int host_conj_string_fast_supported(
    const aigen_rel_host_filter *filter) {
  for (uint32_t index = 0; index < filter->conj_string_count; ++index) {
    const aigen_rel_host_conj_string *term = &filter->conj_string[index];
    for (uint32_t literal = 0; literal < term->literal_count; ++literal)
      if (term->length[literal] > 24u)
        return 0;
  }
  return 1;
}

static __attribute__((noinline)) void host_string_conj_apply(
    const aigen_rel_host_filter *filter, uint64_t rows,
    const void *const *columns, const char *const *bases,
    const uint64_t *input_sel, uint64_t *output_sel, uint64_t *out_rows) {
  uint64_t count = rows;
  for (uint32_t index = 0; index < filter->conj_string_count; ++index) {
    const aigen_rel_host_conj_string *term = &filter->conj_string[index];
    if (index == 0)
      count = host_conj_string_term_filter(term, count, columns, bases,
                                           input_sel, output_sel);
    else
      count = host_conj_string_term_filter(term, count, columns, bases,
                                           output_sel, output_sel);
    if (count == 0)
      break;
  }
  *out_rows = count;
}

static void host_conj_apply(const aigen_rel_host_filter *filter, uint64_t rows,
                            const void *const *columns,
                            const char *const *bases,
                            const uint64_t *input_sel, uint64_t *output_sel,
                            uint64_t *out_rows);
static void host_dnf_apply(const aigen_rel_host_filter *filter, uint64_t rows,
                           const void *const *columns,
                           const char *const *bases,
                           const uint64_t *input_sel, uint64_t *output_sel,
                           uint64_t *out_rows);

/* Host filters compact selections with an unconditional store at the current
 * output slot and advance only on a match; selected never exceeds the visited
 * row, so the trailing store stays inside the caller's rows-bounded buffer. */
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
#if defined(__SSE2__)
    if (!input_sel && !leaf->left_wide &&
        ((!leaf->right_is_column && leaf->constant >= INT32_MIN &&
          leaf->constant <= INT32_MAX) ||
         (leaf->right_is_column && !leaf->right_wide))) {
      const int32_t *left = (const int32_t *)left_data;
      const int32_t *right =
          leaf->right_is_column
              ? (const int32_t *)columns[leaf->other_column]
              : NULL;
      *out_rows = host_compare_sse2_int32(
          left, right, leaf->right_is_column ? 1 : 0,
          (int32_t)leaf->constant, (uint32_t)cmp, rows, output_sel);
      return;
    }
#endif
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
  case AIGEN_REL_HOST_FILTER_STR_CMP: {
    const aigen_raw_slice *slices =
        (const aigen_raw_slice *)columns[filter->str_column];
    const char *base = bases[filter->str_column];
    const char *literal = filter->str_text;
    uint32_t literal_length = filter->str_length;
    uint32_t op = filter->str_op;
    int invert = (op == AIGEN_REL_HOST_STR_NE) ^
                 (filter->str_negate != 0);
    uint64_t selected = 0;
    if (op == AIGEN_REL_HOST_STR_EQ || op == AIGEN_REL_HOST_STR_NE) {
      if (!input_sel) {
        if (literal_length == 1) {
          unsigned char literal_byte = (unsigned char)literal[0];
          for (uint64_t row = 0; row < rows; ++row) {
            aigen_raw_slice slice = slices[row];
            int equal = slice.length == 1 &&
                        (unsigned char)base[slice.offset] == literal_byte;
            output_sel[selected] = row;
            selected += (uint64_t)((equal ^ invert) != 0);
          }
        } else {
          for (uint64_t row = 0; row < rows; ++row) {
            aigen_raw_slice slice = slices[row];
            int equal = host_key_equal_inline(base + slice.offset, slice.length,
                                              literal, literal_length);
            output_sel[selected] = row;
            selected += (uint64_t)((equal ^ invert) != 0);
          }
        }
      } else {
        for (uint64_t row = 0; row < rows; ++row) {
          uint64_t physical = input_sel[row];
          aigen_raw_slice slice = slices[physical];
          int equal = host_key_equal_inline(base + slice.offset, slice.length,
                                            literal, literal_length);
          output_sel[selected] = physical;
          selected += (uint64_t)((equal ^ invert) != 0);
        }
      }
    } else {
      int suffix = op == AIGEN_REL_HOST_STR_ENDS;
      if (!input_sel) {
        for (uint64_t row = 0; row < rows; ++row) {
          aigen_raw_slice slice = slices[row];
          int matched = host_affix_equal(base + slice.offset, slice.length,
                                         literal, literal_length, suffix);
          output_sel[selected] = row;
          selected += (uint64_t)((matched ^ invert) != 0);
        }
      } else {
        for (uint64_t row = 0; row < rows; ++row) {
          uint64_t physical = input_sel[row];
          aigen_raw_slice slice = slices[physical];
          int matched = host_affix_equal(base + slice.offset, slice.length,
                                         literal, literal_length, suffix);
          output_sel[selected] = physical;
          selected += (uint64_t)((matched ^ invert) != 0);
        }
      }
    }
    *out_rows = selected;
    return;
  }
  case AIGEN_REL_HOST_FILTER_RANGE: {
    const aigen_rel_host_range *range = &filter->range;
    const void *range_data = columns[range->column];
    int wide = range->left_wide != 0;
    int64_t lower_bound = range->lower_bound;
    int64_t upper_bound = range->upper_bound;
    int lower_inclusive = range->lower_inclusive != 0;
    int upper_inclusive = range->upper_inclusive != 0;
    switch ((lower_inclusive << 1) | upper_inclusive) {
    case 0:
      HOST_RANGE_FILTER_DISPATCH(>, <, _mm_cmpgt_epi32(values, vlo),
                                 _mm_cmpgt_epi32(vhi, values));
      break;
    case 1:
      HOST_RANGE_FILTER_DISPATCH(
          >, <=, _mm_cmpgt_epi32(values, vlo),
          _mm_xor_si128(_mm_cmpgt_epi32(values, vhi), ones));
      break;
    case 2:
      HOST_RANGE_FILTER_DISPATCH(
          >=, <, _mm_xor_si128(_mm_cmpgt_epi32(vlo, values), ones),
          _mm_cmpgt_epi32(vhi, values));
      break;
    default:
      HOST_RANGE_FILTER_DISPATCH(
          >=, <=, _mm_xor_si128(_mm_cmpgt_epi32(vlo, values), ones),
          _mm_xor_si128(_mm_cmpgt_epi32(values, vhi), ones));
      break;
    }
    return;
  }
  case AIGEN_REL_HOST_FILTER_CONJUNCTION: {
    host_conj_apply(filter, rows, columns, bases, input_sel, output_sel,
                    out_rows);
    return;
  }
  case AIGEN_REL_HOST_FILTER_PREFIX: {
    const aigen_raw_slice *slices =
        (const aigen_raw_slice *)columns[filter->prefix_column];
    const char *base = bases[filter->prefix_column];
    int all_two = 1;
    for (uint32_t literal = 0; literal < filter->prefix_count; ++literal)
      if (filter->prefix_length[literal] != 2u) {
        all_two = 0;
        break;
      }
    uint64_t selected = 0;
    if (all_two) {
      for (uint64_t row = 0; row < rows; ++row) {
        uint64_t physical = input_sel ? input_sel[row] : row;
        aigen_raw_slice slice = slices[physical];
        if (slice.length < 2u)
          continue;
        uint16_t word = 0;
        memcpy(&word, base + slice.offset, sizeof(word));
        for (uint32_t literal = 0; literal < filter->prefix_count; ++literal) {
          if (word == (uint16_t)filter->prefix_head4[literal]) {
            output_sel[selected++] = physical;
            break;
          }
        }
      }
    } else {
      for (uint64_t row = 0; row < rows; ++row) {
        uint64_t physical = input_sel ? input_sel[row] : row;
        aigen_raw_slice slice = slices[physical];
        const char *text = base + slice.offset;
        for (uint32_t literal = 0; literal < filter->prefix_count; ++literal) {
          if (host_affix_equal(text, slice.length,
                               filter->prefix_text[literal],
                               filter->prefix_length[literal], 0)) {
            output_sel[selected++] = physical;
            break;
          }
        }
      }
    }
    *out_rows = selected;
    return;
  }
  case AIGEN_REL_HOST_FILTER_EXPR: {
    uint64_t selected = 0;
    for (uint64_t row = 0; row < rows; ++row) {
      uint64_t physical = input_sel ? input_sel[row] : row;
      if (host_expr_match_row(filter, physical, columns))
        output_sel[selected++] = physical;
    }
    *out_rows = selected;
    return;
  }
  case AIGEN_REL_HOST_FILTER_DNF: {
    host_dnf_apply(filter, rows, columns, bases, input_sel, output_sel,
                   out_rows);
    return;
  }
  default:
    return;
  }
}

static inline int host_conj_cmp_scalar64(int64_t left, int64_t right,
                                         aigen_rel_host_cmp cmp) {
  switch (cmp) {
  case AIGEN_REL_HOST_CMP_EQ:
    return left == right;
  case AIGEN_REL_HOST_CMP_NE:
    return left != right;
  case AIGEN_REL_HOST_CMP_LT:
    return left < right;
  case AIGEN_REL_HOST_CMP_LE:
    return left <= right;
  case AIGEN_REL_HOST_CMP_GT:
    return left > right;
  default:
    return left >= right;
  }
}

static inline int host_conj_cmp_scalar(int32_t left, int32_t right,
                                       aigen_rel_host_cmp cmp) {
  switch (cmp) {
  case AIGEN_REL_HOST_CMP_EQ:
    return left == right;
  case AIGEN_REL_HOST_CMP_NE:
    return left != right;
  case AIGEN_REL_HOST_CMP_LT:
    return left < right;
  case AIGEN_REL_HOST_CMP_LE:
    return left <= right;
  case AIGEN_REL_HOST_CMP_GT:
    return left > right;
  default:
    return left >= right;
  }
}

static inline int host_conj_strings_match(const aigen_rel_host_filter *filter,
                                          uint64_t row,
                                          const void *const *columns,
                                          const char *const *bases) {
  for (uint32_t index = 0; index < filter->conj_string_count; ++index) {
    const aigen_rel_host_conj_string *leaf = &filter->conj_string[index];
    const aigen_raw_slice *slices =
        (const aigen_raw_slice *)columns[leaf->column];
    aigen_raw_slice slice = slices[row];
    const char *base = bases[leaf->column];
    const char *text = base + slice.offset;
    int matched = 0;
    if (slice.length == 4) {
      uint32_t word = 0;
      memcpy(&word, text, sizeof(word));
      for (uint32_t literal = 0; literal < leaf->literal_count; ++literal) {
        if (leaf->length[literal] == 4 && leaf->head4[literal] == word) {
          matched = 1;
          break;
        }
      }
    } else {
      for (uint32_t literal = 0; literal < leaf->literal_count; ++literal) {
        if (host_key_equal_inline(text, slice.length, leaf->text[literal],
                                  leaf->length[literal])) {
          matched = 1;
          break;
        }
      }
    }
    if (!matched)
      return 0;
  }
  return 1;
}

static inline int host_conj_match_row(const aigen_rel_host_filter *filter,
                                      uint64_t row,
                                      const void *const *columns,
                                      const char *const *bases) {
  for (uint32_t index = 0; index < filter->conj_numeric_count; ++index) {
    const aigen_rel_host_conj_leaf *leaf = &filter->conj_numeric[index];
    int64_t left =
        leaf->left_wide
            ? ((const int64_t *)columns[leaf->column])[row]
            : (int64_t)((const int32_t *)columns[leaf->column])[row];
    int64_t right;
    if (!leaf->right_is_column)
      right = leaf->constant;
    else if (leaf->right_wide)
      right = ((const int64_t *)columns[leaf->other_column])[row];
    else
      right = (int64_t)((const int32_t *)columns[leaf->other_column])[row];
    if (!host_conj_cmp_scalar64(left, right, leaf->cmp))
      return 0;
  }
  return host_conj_strings_match(filter, row, columns, bases);
}

#if defined(__SSE2__)
static inline __m128i host_conj_cmp_vector(aigen_rel_host_cmp cmp,
                                           __m128i left, __m128i right,
                                           __m128i ones) {
  switch (cmp) {
  case AIGEN_REL_HOST_CMP_EQ:
    return _mm_cmpeq_epi32(left, right);
  case AIGEN_REL_HOST_CMP_NE:
    return _mm_xor_si128(_mm_cmpeq_epi32(left, right), ones);
  case AIGEN_REL_HOST_CMP_LT:
    return _mm_cmpgt_epi32(right, left);
  case AIGEN_REL_HOST_CMP_LE:
    return _mm_xor_si128(_mm_cmpgt_epi32(left, right), ones);
  case AIGEN_REL_HOST_CMP_GT:
    return _mm_cmpgt_epi32(left, right);
  default:
    return _mm_xor_si128(_mm_cmpgt_epi32(right, left), ones);
  }
}
#endif

static void host_conj_apply(const aigen_rel_host_filter *filter, uint64_t rows,
                            const void *const *columns,
                            const char *const *bases,
                            const uint64_t *input_sel, uint64_t *output_sel,
                            uint64_t *out_rows) {
  uint64_t selected = 0;
  if (filter->conj_numeric_count == 0 && filter->conj_string_count > 0 &&
      host_conj_string_fast_supported(filter)) {
    host_string_conj_apply(filter, rows, columns, bases, input_sel,
                           output_sel, out_rows);
    return;
  }
#if defined(__SSE2__)
  int conj_vector_ok = filter->conj_numeric_count > 0;
  for (uint32_t check = 0; check < filter->conj_numeric_count; ++check) {
    const aigen_rel_host_conj_leaf *leaf = &filter->conj_numeric[check];
    if (leaf->left_wide || (leaf->right_is_column && leaf->right_wide) ||
        (!leaf->right_is_column &&
         (leaf->constant < INT32_MIN || leaf->constant > INT32_MAX))) {
      conj_vector_ok = 0;
      break;
    }
  }
  if (!input_sel && conj_vector_ok) {
    __m128i ones = _mm_set1_epi32(-1);
    const int32_t *left_cols[AIGEN_REL_MAX_COLUMNS];
    const int32_t *right_cols[AIGEN_REL_MAX_COLUMNS];
    __m128i constants[AIGEN_REL_MAX_COLUMNS];
    uint8_t cmps[AIGEN_REL_MAX_COLUMNS];
    for (uint32_t index = 0; index < filter->conj_numeric_count; ++index) {
      const aigen_rel_host_conj_leaf *leaf = &filter->conj_numeric[index];
      left_cols[index] = (const int32_t *)columns[leaf->column];
      right_cols[index] = leaf->right_is_column
                              ? (const int32_t *)columns[leaf->other_column]
                              : NULL;
      constants[index] = _mm_set1_epi32((int32_t)leaf->constant);
      cmps[index] = (uint8_t)leaf->cmp;
    }
    uint64_t row = 0;
    for (; row + 8u <= rows; row += 8u) {
      __m128i mask0 = ones;
      __m128i mask1 = ones;
      for (uint32_t index = 0; index < filter->conj_numeric_count; ++index) {
        const int32_t *left = left_cols[index];
        const int32_t *right = right_cols[index];
        __m128i left0 =
            _mm_loadu_si128((const __m128i *)(left + row));
        __m128i left1 =
            _mm_loadu_si128((const __m128i *)(left + row + 4));
        __m128i right0 =
            right ? _mm_loadu_si128((const __m128i *)(right + row))
                  : constants[index];
        __m128i right1 =
            right ? _mm_loadu_si128((const __m128i *)(right + row + 4))
                  : constants[index];
        aigen_rel_host_cmp cmp = (aigen_rel_host_cmp)cmps[index];
        mask0 = _mm_and_si128(
            mask0, host_conj_cmp_vector(cmp, left0, right0, ones));
        mask1 = _mm_and_si128(
            mask1, host_conj_cmp_vector(cmp, left1, right1, ones));
      }
      uint32_t bits0 = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(mask0));
      uint32_t bits1 = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(mask1));
      while (bits0 != 0) {
        unsigned lane = (unsigned)__builtin_ctz(bits0);
        bits0 &= bits0 - 1u;
        uint64_t candidate = row + lane;
        if (host_conj_strings_match(filter, candidate, columns, bases))
          output_sel[selected++] = candidate;
      }
      while (bits1 != 0) {
        unsigned lane = (unsigned)__builtin_ctz(bits1);
        bits1 &= bits1 - 1u;
        uint64_t candidate = row + 4u + lane;
        if (host_conj_strings_match(filter, candidate, columns, bases))
          output_sel[selected++] = candidate;
      }
    }
    for (; row + 4u <= rows; row += 4u) {
      __m128i mask = ones;
      for (uint32_t index = 0; index < filter->conj_numeric_count; ++index) {
        const int32_t *left = left_cols[index];
        const int32_t *right = right_cols[index];
        __m128i left_vec = _mm_loadu_si128((const __m128i *)(left + row));
        __m128i right_vec =
            right ? _mm_loadu_si128((const __m128i *)(right + row))
                  : constants[index];
        mask = _mm_and_si128(
            mask, host_conj_cmp_vector((aigen_rel_host_cmp)cmps[index],
                                       left_vec, right_vec, ones));
      }
      uint32_t bits = (uint32_t)_mm_movemask_ps(_mm_castsi128_ps(mask));
      while (bits != 0) {
        unsigned lane = (unsigned)__builtin_ctz(bits);
        bits &= bits - 1u;
        uint64_t candidate = row + lane;
        if (host_conj_strings_match(filter, candidate, columns, bases))
          output_sel[selected++] = candidate;
      }
    }
    for (; row < rows; ++row) {
      if (host_conj_match_row(filter, row, columns, bases))
        output_sel[selected++] = row;
    }
    *out_rows = selected;
    return;
  }
#endif
  for (uint64_t row = 0; row < rows; ++row) {
    uint64_t physical = input_sel ? input_sel[row] : row;
    if (host_conj_match_row(filter, physical, columns, bases))
      output_sel[selected++] = physical;
  }
  *out_rows = selected;
}

static inline int host_dnf_leaf_match(const aigen_rel_host_conj_leaf *leaf,
                                      uint64_t row,
                                      const void *const *columns) {
  int64_t left =
      leaf->left_wide
          ? ((const int64_t *)columns[leaf->column])[row]
          : (int64_t)((const int32_t *)columns[leaf->column])[row];
  int64_t right;
  if (!leaf->right_is_column)
    right = leaf->constant;
  else if (leaf->right_wide)
    right = ((const int64_t *)columns[leaf->other_column])[row];
  else
    right = (int64_t)((const int32_t *)columns[leaf->other_column])[row];
  return host_conj_cmp_scalar64(left, right, leaf->cmp);
}

static inline int host_dnf_branch_match(
    const aigen_rel_host_dnf_branch *branch,
    const host_string_pack *packs, uint64_t row,
    const void *const *columns, const char *const *bases) {
  for (uint32_t index = 0; index < branch->in_count; ++index) {
    const aigen_rel_host_dnf_in *in = &branch->in[index];
    int64_t value =
        in->wide ? ((const int64_t *)columns[in->column])[row]
                 : (int64_t)((const int32_t *)columns[in->column])[row];
    int found;
    if (in->has_bits) {
      uint64_t offset = (uint64_t)value - (uint64_t)in->bit_base;
      found = (int)((offset < 64u) &
                    (uint32_t)((in->bits >> (offset & 63u)) & 1u));
    } else {
      found = 0;
      for (uint32_t slot = 0; slot < in->value_count; ++slot)
        if (value == in->values[slot]) {
          found = 1;
          break;
        }
    }
    if (!found)
      return 0;
  }
  for (uint32_t index = 0; index < branch->numeric_count; ++index)
    if (!host_dnf_leaf_match(&branch->numeric[index], row, columns))
      return 0;
  for (uint32_t index = 0; index < branch->string_count; ++index) {
    const aigen_rel_host_dnf_string *term = &branch->strings[index];
    const aigen_raw_slice *slices =
        (const aigen_raw_slice *)columns[term->column];
    int matched =
        host_string_pack_match(&packs[index], slices, bases[term->column],
                               row);
    if (((matched != 0) ^ (term->negate != 0)) == 0)
      return 0;
  }
  for (uint32_t index = 0; index < branch->like_count; ++index) {
    const aigen_rel_host_dnf_like *like = &branch->likes[index];
    const aigen_raw_slice *slices =
        (const aigen_raw_slice *)columns[like->column];
    aigen_raw_slice slice = slices[row];
    const char *text = bases[like->column] + slice.offset;
    int matched;
    if (like->prefix_length != 0) {
      uint32_t prefix_length = like->prefix_length;
      matched = slice.length >= prefix_length &&
                host_key_equal_inline(text, prefix_length, like->pattern, prefix_length);
    } else {
      matched = aigen_rel_like_program_bytes(
                    text, slice.length, like->pattern,
                    like->pattern_length, &like->program) != 0;
    }
    if (((matched != 0) ^ (like->negate != 0)) == 0)
      return 0;
  }
  return 1;
}

static __attribute__((noinline)) void host_dnf_apply(
    const aigen_rel_host_filter *filter, uint64_t rows,
    const void *const *columns, const char *const *bases,
    const uint64_t *input_sel, uint64_t *output_sel, uint64_t *out_rows) {
  host_string_pack packs[AIGEN_REL_HOST_DNF_MAX_BRANCHES]
                        [AIGEN_REL_HOST_DNF_MAX_STRINGS];
  for (uint32_t branch = 0; branch < filter->dnf_branch_count; ++branch) {
    const aigen_rel_host_dnf_branch *source = &filter->dnf[branch];
    for (uint32_t index = 0; index < source->string_count; ++index) {
      const aigen_rel_host_dnf_string *term = &source->strings[index];
      host_string_pack_prepare(&packs[branch][index], term->text,
                               term->length, term->literal_count);
    }
  }
  uint64_t selected = 0;
  for (uint64_t row = 0; row < rows; ++row) {
    uint64_t physical = input_sel ? input_sel[row] : row;
    int matched = 0;
    for (uint32_t branch = 0; branch < filter->dnf_branch_count; ++branch)
      if (host_dnf_branch_match(&filter->dnf[branch], packs[branch],
                                physical, columns, bases)) {
        matched = 1;
        break;
      }
    output_sel[selected] = physical;
    selected += (uint64_t)matched;
  }
  *out_rows = selected;
}

static int host_project_numeric_supported(const aigen_rel_plan *plan,
                                          const aigen_rel_node *schema,
                                          uint32_t index, uint32_t depth) {
  if (depth > 32u || index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  switch (expr->kind) {
  case AIGEN_REL_EXPR_COLUMN:
    if (expr->column >= schema->out_count)
      return 0;
    {
      aigen_rel_type type = schema->out_types[expr->column];
      return type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_I64 ||
             type == AIGEN_REL_TYPE_DATE || type == AIGEN_REL_TYPE_DEC2 ||
             type == AIGEN_REL_TYPE_DEC4 || type == AIGEN_REL_TYPE_DEC6;
    }
  case AIGEN_REL_EXPR_CONST_I64:
    return 1;
  case AIGEN_REL_EXPR_ADD:
  case AIGEN_REL_EXPR_SUB:
  case AIGEN_REL_EXPR_MUL:
  case AIGEN_REL_EXPR_DIV_F64:
    return host_project_numeric_supported(plan, schema, expr->left,
                                          depth + 1) &&
           host_project_numeric_supported(plan, schema, expr->right,
                                          depth + 1);
  case AIGEN_REL_EXPR_DATE_YEAR:
    return host_project_numeric_supported(plan, schema, expr->left,
                                          depth + 1);
  default:
    return 0;
  }
}

static int host_project_expr_compile(const aigen_rel_plan *plan,
                                     const aigen_rel_node *schema,
                                     uint32_t index,
                                     aigen_rel_host_project_expr *out) {
  memset(out, 0, sizeof(*out));
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  switch (expr->kind) {
  case AIGEN_REL_EXPR_COLUMN:
    if (expr->column >= schema->out_count)
      return 0;
    out->kind = AIGEN_REL_HOST_PROJECT_COLUMN;
    out->column = expr->column;
    return 1;
  case AIGEN_REL_EXPR_CONST_I64:
    out->kind = AIGEN_REL_HOST_PROJECT_CONST_I64;
    out->constant = expr->value;
    return 1;
  case AIGEN_REL_EXPR_STR_SUBSTR:
    if (expr->left >= plan->expr_count)
      return 0;
    {
      const aigen_rel_expr *column = &plan->expr[expr->left];
      if (column->kind != AIGEN_REL_EXPR_COLUMN ||
          column->column >= schema->out_count ||
          schema->out_types[column->column] != AIGEN_REL_TYPE_STR)
        return 0;
      out->kind = AIGEN_REL_HOST_PROJECT_SUBSTR;
      out->column = column->column;
      out->start = (uint32_t)expr->value;
      out->length = (uint32_t)expr->text_length;
      return 1;
    }
  default:
    if (!host_project_numeric_supported(plan, schema, index, 0))
      return 0;
    out->kind = AIGEN_REL_HOST_PROJECT_NUMERIC;
    out->expr_index = index;
    return 1;
  }
}

int aigen_rel_host_project_compile(const aigen_rel_plan *plan,
                                   uint32_t node_index,
                                   aigen_rel_host_project *project) {
  if (!plan || !project || node_index >= plan->node_count)
    return 0;
  memset(project, 0, sizeof(*project));
  const aigen_rel_node *node = &plan->node[node_index];
  if (node->kind != AIGEN_REL_NODE_PROJECT ||
      node->u.project.count == 0 ||
      node->u.project.count > AIGEN_REL_MAX_COLUMNS ||
      node->u.project.input >= plan->node_count)
    return 0;
  const aigen_rel_node *schema = &plan->node[node->u.project.input];
  for (uint32_t column = 0; column < node->u.project.count; ++column) {
    if (!host_project_expr_compile(plan, schema,
                                   node->u.project.expr[column],
                                   &project->expr[column])) {
      memset(project, 0, sizeof(*project));
      return 0;
    }
  }
  project->count = node->u.project.count;
  return 1;
}

static int host_eval_numeric(const aigen_rel_plan *plan,
                             const aigen_rel_node *schema, uint32_t index,
                             uint64_t physical, const void *const *in_col,
                             int *is_f64, int64_t *i64_out, double *f64_out) {
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  switch (expr->kind) {
  case AIGEN_REL_EXPR_COLUMN:
    if (expr->column >= schema->out_count)
      return 0;
    {
      aigen_rel_type type = schema->out_types[expr->column];
      const void *data = in_col[expr->column];
      if (type == AIGEN_REL_TYPE_F64) {
        *is_f64 = 1;
        *f64_out = ((const double *)data)[physical];
        return 1;
      }
      if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE) {
        *is_f64 = 0;
        *i64_out = ((const int32_t *)data)[physical];
        return 1;
      }
      if (type == AIGEN_REL_TYPE_I64 || type == AIGEN_REL_TYPE_DEC2 ||
          type == AIGEN_REL_TYPE_DEC4 || type == AIGEN_REL_TYPE_DEC6) {
        *is_f64 = 0;
        *i64_out = ((const int64_t *)data)[physical];
        return 1;
      }
      return 0;
    }
  case AIGEN_REL_EXPR_CONST_I64:
    *is_f64 = 0;
    *i64_out = expr->value;
    return 1;
  case AIGEN_REL_EXPR_ADD:
  case AIGEN_REL_EXPR_SUB:
  case AIGEN_REL_EXPR_MUL: {
    int left_f64 = 0, right_f64 = 0;
    int64_t left = 0, right = 0;
    double left_double = 0.0, right_double = 0.0;
    if (!host_eval_numeric(plan, schema, expr->left, physical, in_col,
                           &left_f64, &left, &left_double) ||
        !host_eval_numeric(plan, schema, expr->right, physical, in_col,
                           &right_f64, &right, &right_double) ||
        left_f64 || right_f64)
      return 0;
    uint64_t result;
    if (expr->kind == AIGEN_REL_EXPR_ADD)
      result = (uint64_t)left + (uint64_t)right;
    else if (expr->kind == AIGEN_REL_EXPR_SUB)
      result = (uint64_t)left - (uint64_t)right;
    else
      result = (uint64_t)left * (uint64_t)right;
    *is_f64 = 0;
    *i64_out = (int64_t)result;
    return 1;
  }
  case AIGEN_REL_EXPR_DIV_F64: {
    int left_f64 = 0, right_f64 = 0;
    int64_t left = 0, right = 0;
    double left_double = 0.0, right_double = 0.0;
    if (!host_eval_numeric(plan, schema, expr->left, physical, in_col,
                           &left_f64, &left, &left_double) ||
        !host_eval_numeric(plan, schema, expr->right, physical, in_col,
                           &right_f64, &right, &right_double) ||
        left_f64 || right_f64)
      return 0;
    *is_f64 = 1;
    *f64_out = (double)left / (double)right;
    return 1;
  }
  case AIGEN_REL_EXPR_DATE_YEAR: {
    int child_f64 = 0;
    int64_t child = 0;
    double child_double = 0.0;
    if (!host_eval_numeric(plan, schema, expr->left, physical, in_col,
                           &child_f64, &child, &child_double) ||
        child_f64)
      return 0;
    *is_f64 = 0;
    *i64_out = aigen_rel_date_year(child);
    return 1;
  }
  default:
    return 0;
  }
}

void aigen_rel_host_project_apply(const aigen_rel_plan *plan,
                                  const aigen_rel_host_project *project,
                                  uint32_t node_index, uint64_t rows,
                                  const void *const *in_col,
                                  const char *const *in_base,
                                  const uint64_t *in_sel,
                                  void *const *out_col,
                                  const char *const *out_base) {
  const aigen_rel_node *node = &plan->node[node_index];
  const aigen_rel_node *schema = &plan->node[node->u.project.input];
  for (uint32_t column = 0; column < project->count; ++column) {
    const aigen_rel_host_project_expr *expr = &project->expr[column];
    aigen_rel_type out_type = node->out_types[column];
    switch (expr->kind) {
    case AIGEN_REL_HOST_PROJECT_COLUMN: {
      aigen_rel_type in_type = schema->out_types[expr->column];
      const void *source = in_col[expr->column];
      void *target = out_col[column];
      if (in_type == AIGEN_REL_TYPE_STR) {
        const aigen_raw_slice *in_slices =
            (const aigen_raw_slice *)source;
        aigen_raw_slice *out_slices = (aigen_raw_slice *)target;
        for (uint64_t row = 0; row < rows; ++row) {
          uint64_t physical = in_sel ? in_sel[row] : row;
          out_slices[row] = in_slices[physical];
        }
      } else if (in_type == AIGEN_REL_TYPE_I32 ||
                 in_type == AIGEN_REL_TYPE_DATE) {
        const int32_t *in_values = (const int32_t *)source;
        int32_t *out_values = (int32_t *)target;
        for (uint64_t row = 0; row < rows; ++row) {
          uint64_t physical = in_sel ? in_sel[row] : row;
          out_values[row] = in_values[physical];
        }
      } else if (in_type == AIGEN_REL_TYPE_F64) {
        const double *in_values = (const double *)source;
        double *out_values = (double *)target;
        for (uint64_t row = 0; row < rows; ++row) {
          uint64_t physical = in_sel ? in_sel[row] : row;
          out_values[row] = in_values[physical];
        }
      } else {
        const int64_t *in_values = (const int64_t *)source;
        int64_t *out_values = (int64_t *)target;
        for (uint64_t row = 0; row < rows; ++row) {
          uint64_t physical = in_sel ? in_sel[row] : row;
          out_values[row] = in_values[physical];
        }
      }
      break;
    }
    case AIGEN_REL_HOST_PROJECT_CONST_I64:
      if (out_type == AIGEN_REL_TYPE_F64) {
        double *out_values = (double *)out_col[column];
        for (uint64_t row = 0; row < rows; ++row)
          out_values[row] = (double)expr->constant;
      } else if (out_type == AIGEN_REL_TYPE_I32 ||
                 out_type == AIGEN_REL_TYPE_DATE) {
        int32_t *out_values = (int32_t *)out_col[column];
        for (uint64_t row = 0; row < rows; ++row)
          out_values[row] = (int32_t)expr->constant;
      } else {
        int64_t *out_values = (int64_t *)out_col[column];
        for (uint64_t row = 0; row < rows; ++row)
          out_values[row] = expr->constant;
      }
      break;
    case AIGEN_REL_HOST_PROJECT_SUBSTR: {
      const aigen_raw_slice *in_slices =
          (const aigen_raw_slice *)in_col[expr->column];
      aigen_raw_slice *out_slices = (aigen_raw_slice *)out_col[column];
      const char *source_base = in_base[expr->column];
      const char *target_base = out_base[column];
      uint32_t start = expr->start;
      uint32_t length = expr->length;
      for (uint64_t row = 0; row < rows; ++row) {
        uint64_t physical = in_sel ? in_sel[row] : row;
        aigen_raw_slice slice = in_slices[physical];
        uint32_t clamped =
            start < slice.length ? start : slice.length;
        uint32_t remaining = slice.length - clamped;
        uint32_t take = length < remaining ? length : remaining;
        const char *pointer = source_base + slice.offset + clamped;
        out_slices[row] = aigen_raw_slice_make(
            (uint64_t)(pointer - target_base), take);
      }
      break;
    }
    default: {
      for (uint64_t row = 0; row < rows; ++row) {
        uint64_t physical = in_sel ? in_sel[row] : row;
        int is_f64 = 0;
        int64_t value_i64 = 0;
        double value_f64 = 0.0;
        (void)host_eval_numeric(plan, schema, expr->expr_index, physical,
                                in_col, &is_f64, &value_i64, &value_f64);
        if (out_type == AIGEN_REL_TYPE_F64) {
          double *out_values = (double *)out_col[column];
          out_values[row] = is_f64 ? value_f64 : (double)value_i64;
        } else if (out_type == AIGEN_REL_TYPE_I32 ||
                   out_type == AIGEN_REL_TYPE_DATE) {
          int32_t *out_values = (int32_t *)out_col[column];
          out_values[row] = (int32_t)value_i64;
        } else {
          int64_t *out_values = (int64_t *)out_col[column];
          out_values[row] = value_i64;
        }
      }
      break;
    }
    }
  }
}
