#include "aigen_rel_raw.h"

#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
#define RAW_FAST_INLINE __attribute__((always_inline)) inline
#else
#define RAW_FAST_INLINE inline
#endif

static int raw_supported_number(aigen_rel_type type) {
  return type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_I64 ||
         type == AIGEN_REL_TYPE_DATE || type == AIGEN_REL_TYPE_DEC2;
}

static aigen_rel_expr_kind raw_swapped_op(aigen_rel_expr_kind op) {
  switch (op) {
  case AIGEN_REL_EXPR_LT:
    return AIGEN_REL_EXPR_GT;
  case AIGEN_REL_EXPR_LE:
    return AIGEN_REL_EXPR_GE;
  case AIGEN_REL_EXPR_GT:
    return AIGEN_REL_EXPR_LT;
  case AIGEN_REL_EXPR_GE:
    return AIGEN_REL_EXPR_LE;
  default:
    return op;
  }
}

static int32_t raw_column_of(const aigen_rel_plan *plan, uint32_t index,
                             const aigen_rel_node *scan_spec) {
  if (index >= plan->expr_count)
    return -1;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind != AIGEN_REL_EXPR_COLUMN ||
      expr->column >= scan_spec->out_count)
    return -1;
  return (int32_t)expr->column;
}

static int32_t raw_add_node(aigen_rel_raw_program *program) {
  if (program->node_count >= AIGEN_REL_RAW_MAX_NODES)
    return -1;
  int32_t index = (int32_t)program->node_count++;
  memset(&program->node[index], 0, sizeof(program->node[index]));
  program->node[index].left = -1;
  program->node[index].right = -1;
  return index;
}

static void raw_civil_from_days(int32_t days, int *year, unsigned *month,
                                unsigned *day) {
  int32_t z = days + 719468;
  int era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);
  unsigned yoe =
      (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
  int y = (int)yoe + era * 400;
  unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
  unsigned mp = (5u * doy + 2u) / 153u;
  unsigned d = doy - (153u * mp + 2u) / 5u + 1u;
  unsigned m = mp < 10u ? mp + 3u : mp - 9u;
  *year = y + (m <= 2u);
  *month = m;
  *day = d;
}

static int raw_format_date(int64_t days, char out[11]) {
  if (days < INT32_MIN || days > INT32_MAX)
    return 0;
  int year = 0;
  unsigned month = 0;
  unsigned day = 0;
  raw_civil_from_days((int32_t)days, &year, &month, &day);
  if (year < 0 || year > 9999)
    return 0;
  out[0] = (char)('0' + (year / 1000) % 10);
  out[1] = (char)('0' + (year / 100) % 10);
  out[2] = (char)('0' + (year / 10) % 10);
  out[3] = (char)('0' + year % 10);
  out[4] = '-';
  out[5] = (char)('0' + month / 10u);
  out[6] = (char)('0' + month % 10u);
  out[7] = '-';
  out[8] = (char)('0' + day / 10u);
  out[9] = (char)('0' + day % 10u);
  out[10] = '\0';
  return 1;
}

static int raw_compile_leaf(const aigen_rel_node *scan_spec,
                            aigen_rel_raw_program *program,
                            aigen_rel_expr_kind op, int32_t column,
                            int32_t right_column, int64_t constant,
                            const char *text, uint32_t text_length,
                            int32_t *out) {
  int32_t index = raw_add_node(program);
  if (index < 0)
    return 0;
  aigen_rel_raw_node *node = &program->node[index];
  node->kind = AIGEN_REL_RAW_NODE_LEAF;
  node->op = (uint8_t)op;
  node->left = column;
  node->right = right_column;
  aigen_rel_type type = scan_spec->out_types[column];
  node->type = (uint8_t)type;
  if (right_column >= 0) {
    node->flags |= AIGEN_REL_RAW_FLAG_RIGHT_COLUMN;
  } else if (raw_supported_number(type)) {
    node->constant = constant;
    if (type == AIGEN_REL_TYPE_DATE &&
        raw_format_date(constant, node->date_text)) {
      node->flags |= AIGEN_REL_RAW_FLAG_DATE_CONST;
      node->date_key = (int32_t)((node->date_text[0] - '0') * 10000000 +
                                 (node->date_text[1] - '0') * 1000000 +
                                 (node->date_text[2] - '0') * 100000 +
                                 (node->date_text[3] - '0') * 10000 +
                                 (node->date_text[5] - '0') * 1000 +
                                 (node->date_text[6] - '0') * 100 +
                                 (node->date_text[8] - '0') * 10 +
                                 (node->date_text[9] - '0'));
    }
  } else if (type == AIGEN_REL_TYPE_STR) {
    node->text = text;
    node->text_length = text_length;
    if (op == AIGEN_REL_EXPR_STR_LIKE)
      aigen_rel_like_compile_pattern(text ? text : "", text_length,
                                     &node->like);
  } else {
    program->node_count--;
    return 0;
  }
  program->column_mask |= 1u << (uint32_t)column;
  if (right_column >= 0)
    program->column_mask |= 1u << (uint32_t)right_column;
  *out = index;
  return 1;
}

static int raw_compile_expr(const aigen_rel_plan *plan,
                            const aigen_rel_node *scan_spec,
                            aigen_rel_raw_program *program, uint32_t expr_index,
                            int32_t *out) {
  if (expr_index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[expr_index];
  switch (expr->kind) {
  case AIGEN_REL_EXPR_AND:
  case AIGEN_REL_EXPR_OR: {
    int32_t left = -1;
    int32_t right = -1;
    if (!raw_compile_expr(plan, scan_spec, program, expr->left, &left) ||
        !raw_compile_expr(plan, scan_spec, program, expr->right, &right))
      return 0;
    int32_t index = raw_add_node(program);
    if (index < 0)
      return 0;
    aigen_rel_raw_node *node = &program->node[index];
    node->kind = expr->kind == AIGEN_REL_EXPR_AND ? AIGEN_REL_RAW_NODE_AND
                                                 : AIGEN_REL_RAW_NODE_OR;
    node->left = left;
    node->right = right;
    *out = index;
    return 1;
  }
  case AIGEN_REL_EXPR_NOT: {
    int32_t child = -1;
    if (!raw_compile_expr(plan, scan_spec, program, expr->left, &child))
      return 0;
    int32_t index = raw_add_node(program);
    if (index < 0)
      return 0;
    aigen_rel_raw_node *node = &program->node[index];
    node->kind = AIGEN_REL_RAW_NODE_NOT;
    node->left = child;
    *out = index;
    return 1;
  }
  case AIGEN_REL_EXPR_STR_STARTS:
  case AIGEN_REL_EXPR_STR_ENDS:
  case AIGEN_REL_EXPR_STR_LIKE: {
    int32_t column = raw_column_of(plan, expr->left, scan_spec);
    const aigen_rel_expr *right =
        expr->right < plan->expr_count ? &plan->expr[expr->right] : NULL;
    if (column < 0 || !right || right->kind != AIGEN_REL_EXPR_CONST_STR ||
        scan_spec->out_types[column] != AIGEN_REL_TYPE_STR)
      return 0;
    return raw_compile_leaf(scan_spec, program, expr->kind, column, -1, 0,
                            right->text, right->text_length, out);
  }
  case AIGEN_REL_EXPR_EQ:
  case AIGEN_REL_EXPR_NE:
  case AIGEN_REL_EXPR_LT:
  case AIGEN_REL_EXPR_LE:
  case AIGEN_REL_EXPR_GT:
  case AIGEN_REL_EXPR_GE: {
    if (expr->left >= plan->expr_count || expr->right >= plan->expr_count)
      return 0;
    int32_t left_column = raw_column_of(plan, expr->left, scan_spec);
    int32_t right_column = raw_column_of(plan, expr->right, scan_spec);
    const aigen_rel_expr *left_expr = &plan->expr[expr->left];
    const aigen_rel_expr *right_expr = &plan->expr[expr->right];
    aigen_rel_expr_kind op = expr->kind;
    if (left_column >= 0 && right_column >= 0) {
      aigen_rel_type type = scan_spec->out_types[left_column];
      if (type != scan_spec->out_types[right_column])
        return 0;
      if (type == AIGEN_REL_TYPE_STR) {
        if (op != AIGEN_REL_EXPR_EQ && op != AIGEN_REL_EXPR_NE)
          return 0;
      } else if (!raw_supported_number(type)) {
        return 0;
      }
      return raw_compile_leaf(scan_spec, program, op, left_column,
                              right_column, 0, NULL, 0, out);
    }
    if (left_column >= 0 &&
        raw_supported_number(scan_spec->out_types[left_column]) &&
        right_expr->kind == AIGEN_REL_EXPR_CONST_I64) {
      return raw_compile_leaf(scan_spec, program, op, left_column, -1,
                              right_expr->value, NULL, 0, out);
    }
    if (right_column >= 0 &&
        raw_supported_number(scan_spec->out_types[right_column]) &&
        left_expr->kind == AIGEN_REL_EXPR_CONST_I64) {
      return raw_compile_leaf(scan_spec, program, raw_swapped_op(op),
                              right_column, -1, left_expr->value, NULL, 0, out);
    }
    if (left_column >= 0 &&
        scan_spec->out_types[left_column] == AIGEN_REL_TYPE_STR &&
        right_expr->kind == AIGEN_REL_EXPR_CONST_STR &&
        (op == AIGEN_REL_EXPR_EQ || op == AIGEN_REL_EXPR_NE)) {
      return raw_compile_leaf(scan_spec, program, op, left_column, -1, 0,
                              right_expr->text, right_expr->text_length, out);
    }
    if (right_column >= 0 &&
        scan_spec->out_types[right_column] == AIGEN_REL_TYPE_STR &&
        left_expr->kind == AIGEN_REL_EXPR_CONST_STR &&
        (op == AIGEN_REL_EXPR_EQ || op == AIGEN_REL_EXPR_NE)) {
      return raw_compile_leaf(scan_spec, program, op, right_column, -1, 0,
                              left_expr->text, left_expr->text_length, out);
    }
    return 0;
  }
  default:
    return 0;
  }
}

static int raw_flatten_all(const aigen_rel_raw_program *program,
                           uint32_t node_index, uint32_t *count) {
  if (node_index >= program->node_count)
    return 0;
  const aigen_rel_raw_node *node = &program->node[node_index];
  if (node->kind == AIGEN_REL_RAW_NODE_AND) {
    return raw_flatten_all(program, (uint32_t)node->left, count) &&
           raw_flatten_all(program, (uint32_t)node->right, count);
  }
  if (node->kind != AIGEN_REL_RAW_NODE_LEAF ||
      *count >= AIGEN_REL_RAW_MAX_NODES)
    return 0;
  (*count)++;
  return 1;
}

static void raw_collect_all(const aigen_rel_raw_program *program,
                            uint32_t node_index,
                            aigen_rel_raw_program *mutable) {
  const aigen_rel_raw_node *node = &program->node[node_index];
  if (node->kind == AIGEN_REL_RAW_NODE_AND) {
    raw_collect_all(program, (uint32_t)node->left, mutable);
    raw_collect_all(program, (uint32_t)node->right, mutable);
    return;
  }
  mutable->flat_child[mutable->flat_count++] = (uint16_t)node_index;
}

static int raw_filter_op_for_expr(aigen_rel_expr_kind kind,
                                  aigen_raw_filter_op *out) {
  switch (kind) {
  case AIGEN_REL_EXPR_EQ:
    *out = AIGEN_RAW_FILTER_EQ;
    return 1;
  case AIGEN_REL_EXPR_NE:
    *out = AIGEN_RAW_FILTER_NE;
    return 1;
  case AIGEN_REL_EXPR_LT:
    *out = AIGEN_RAW_FILTER_LT;
    return 1;
  case AIGEN_REL_EXPR_LE:
    *out = AIGEN_RAW_FILTER_LE;
    return 1;
  case AIGEN_REL_EXPR_GT:
    *out = AIGEN_RAW_FILTER_GT;
    return 1;
  case AIGEN_REL_EXPR_GE:
    *out = AIGEN_RAW_FILTER_GE;
    return 1;
  default:
    return 0;
  }
}

static void raw_build_fast_filter(aigen_rel_raw_program *program) {
  if (!program->flat_all || program->flat_count == 0 ||
      program->flat_count > AIGEN_RAW_FILTER_MAX_LEAVES)
    return;
  for (uint32_t index = 0; index < program->flat_count; ++index) {
    const aigen_rel_raw_node *leaf =
        &program->node[program->flat_child[index]];
    if (leaf->kind != AIGEN_REL_RAW_NODE_LEAF ||
        (leaf->flags & AIGEN_REL_RAW_FLAG_RIGHT_COLUMN) ||
        !raw_supported_number((aigen_rel_type)leaf->type))
      return;
    aigen_raw_filter_op op;
    if (!raw_filter_op_for_expr((aigen_rel_expr_kind)leaf->op, &op))
      return;
    aigen_raw_filter_leaf *target = &program->fast_filter.leaf[index];
    target->column = (uint8_t)leaf->left;
    target->type = leaf->type;
    target->op = (uint8_t)op;
    target->constant = leaf->constant;
  }
  program->fast_filter.leaf_count = program->flat_count;
  program->fast_filter_supported = 1;
}

int aigen_rel_raw_compile(const aigen_rel_plan *plan,
                          const aigen_rel_node *scan_spec, uint32_t predicate,
                          aigen_rel_raw_program *program) {
  if (!plan || !scan_spec || !program)
    return 0;
  memset(program, 0, sizeof(*program));
  program->root = -1;
  if (!raw_compile_expr(plan, scan_spec, program, predicate, &program->root) ||
      program->root < 0)
    return 0;
  uint32_t count = 0;
  if (raw_flatten_all(program, (uint32_t)program->root, &count)) {
    program->flat_all = 1;
    raw_collect_all(program, (uint32_t)program->root, program);
  }
  program->supported = 1;
  raw_build_fast_filter(program);
  return 1;
}

static int raw_leap_year(int year) {
  return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
}

static RAW_FAST_INLINE unsigned raw_days_in_month(int year, unsigned month) {
  static const unsigned days[12] = {31, 28, 31, 30, 31, 30,
                                    31, 31, 30, 31, 30, 31};
  if (month == 2 && raw_leap_year(year))
    return 29;
  return days[month - 1];
}

static RAW_FAST_INLINE uint32_t raw_load_le32(const unsigned char *text) {
  return (uint32_t)text[0] | ((uint32_t)text[1] << 8) |
         ((uint32_t)text[2] << 16) | ((uint32_t)text[3] << 24);
}

static RAW_FAST_INLINE uint32_t raw_load_le16(const unsigned char *text) {
  return (uint32_t)text[0] | ((uint32_t)text[1] << 8);
}

static RAW_FAST_INLINE int raw_digits4(uint32_t word) {
  return (word & 0xF0F0F0F0u) == 0x30303030u &&
         ((word + 0x06060606u) & 0xF0F0F0F0u) == 0x30303030u;
}

static RAW_FAST_INLINE int raw_digits2(uint32_t word) {
  return (word & 0xF0F0u) == 0x3030u &&
         ((word + 0x0606u) & 0xF0F0u) == 0x3030u;
}

static RAW_FAST_INLINE uint32_t raw_value4(uint32_t word) {
  return (word & 0xFu) * 1000u + ((word >> 8) & 0xFu) * 100u +
         ((word >> 16) & 0xFu) * 10u + ((word >> 24) & 0xFu);
}

static RAW_FAST_INLINE uint32_t raw_value2(uint32_t word) {
  return (word & 0xFu) * 10u + ((word >> 8) & 0xFu);
}

/* Fast canonical ISO date key and calendar validation. Returns 0 for
 * non-canonical or invalid calendar dates so the caller falls back to the
 * exact scalar parser. */
static RAW_FAST_INLINE int raw_fast_date_key(const char *text,
                                             uint32_t length, int32_t *key) {
  if (length != 10u || text[4] != '-' || text[7] != '-')
    return 0;
  const unsigned char *bytes = (const unsigned char *)text;
  uint32_t year_word = raw_load_le32(bytes);
  uint32_t month_word = raw_load_le16(bytes + 5);
  uint32_t day_word = raw_load_le16(bytes + 8);
  if (!raw_digits4(year_word) || !raw_digits2(month_word) ||
      !raw_digits2(day_word))
    return 0;
  unsigned year = raw_value4(year_word);
  unsigned month = raw_value2(month_word);
  unsigned day = raw_value2(day_word);
  if (month < 1u || month > 12u || day < 1u ||
      day > raw_days_in_month((int)year, month))
    return 0;
  *key = (int32_t)(year * 10000u + month * 100u + day);
  return 1;
}

static RAW_FAST_INLINE int raw_compare_operation(int comparison, uint8_t op) {
  switch ((aigen_rel_expr_kind)op) {
  case AIGEN_REL_EXPR_EQ:
    return comparison == 0;
  case AIGEN_REL_EXPR_NE:
    return comparison != 0;
  case AIGEN_REL_EXPR_LT:
    return comparison < 0;
  case AIGEN_REL_EXPR_LE:
    return comparison <= 0;
  case AIGEN_REL_EXPR_GT:
    return comparison > 0;
  case AIGEN_REL_EXPR_GE:
    return comparison >= 0;
  default:
    return 0;
  }
}

static int raw_compare_i64(int64_t left, int64_t right, uint8_t op) {
  int comparison = left < right ? -1 : (left > right ? 1 : 0);
  return raw_compare_operation(comparison, op);
}

static inline void raw_unpack_slice(const aigen_raw_slice *slice,
                                     uint64_t *offset, uint32_t *length) {
  uint64_t packed = 0;
  memcpy(&packed, slice, sizeof(packed));
  *offset = packed & AIGEN_RAW_SLICE_MAX_OFFSET;
  *length = (uint32_t)(packed >> 40);
}

static int raw_slice_value(uint8_t type, const char *base,
                           aigen_raw_slice slice, int64_t *out) {
  return aigen_raw_parse_scalar((aigen_raw_type)type,
                                base + slice.offset, slice.length, out);
}

static inline int raw_field_compare(const aigen_rel_raw_node *node,
                                    const aigen_raw_tile *tile, uint64_t row,
                                    int *result) {
  const aigen_raw_slice *left_slices = tile->data[node->left];
  if (!left_slices)
    return 0;
  aigen_raw_slice left_slice = left_slices[row];
  if (node->flags & AIGEN_REL_RAW_FLAG_RIGHT_COLUMN) {
    const aigen_raw_slice *right_slices = tile->data[node->right];
    if (!right_slices)
      return 0;
    aigen_raw_slice right_slice = right_slices[row];
    if (node->type == AIGEN_REL_TYPE_STR) {
      int equal = left_slice.length == right_slice.length &&
                  (left_slice.length == 0 ||
                   memcmp(tile->base + left_slice.offset,
                          tile->base + right_slice.offset,
                          left_slice.length) == 0);
      *result = node->op == AIGEN_REL_EXPR_EQ ? equal : !equal;
      return 1;
    }
    if (node->type == AIGEN_REL_TYPE_DATE) {
      const char *left_text = tile->base + left_slice.offset;
      const char *right_text = tile->base + right_slice.offset;
      int32_t left_key = 0;
      int32_t right_key = 0;
      if (raw_fast_date_key(left_text, left_slice.length, &left_key) &&
          raw_fast_date_key(right_text, right_slice.length, &right_key)) {
        *result = raw_compare_operation(
            left_key < right_key ? -1 : (left_key > right_key ? 1 : 0),
            node->op);
        return 1;
      }
    }
    int64_t left_value = 0;
    int64_t right_value = 0;
    if (!raw_slice_value(node->type, tile->base, left_slice, &left_value) ||
        !raw_slice_value(node->type, tile->base, right_slice, &right_value))
      return 0;
    *result = raw_compare_i64(left_value, right_value, node->op);
    return 1;
  }
  if (node->type == AIGEN_REL_TYPE_STR) {
    const char *text = tile->base + left_slice.offset;
    if (node->op == AIGEN_REL_EXPR_EQ || node->op == AIGEN_REL_EXPR_NE) {
      int equal = left_slice.length == node->text_length &&
                  (left_slice.length == 0 ||
                   memcmp(text, node->text, left_slice.length) == 0);
      *result = node->op == AIGEN_REL_EXPR_EQ ? equal : !equal;
      return 1;
    }
    if (node->op == AIGEN_REL_EXPR_STR_STARTS) {
      *result = left_slice.length >= node->text_length &&
                (node->text_length == 0 ||
                 memcmp(text, node->text, node->text_length) == 0);
      return 1;
    }
    if (node->op == AIGEN_REL_EXPR_STR_ENDS) {
      *result = left_slice.length >= node->text_length &&
                (node->text_length == 0 ||
                 memcmp(text + left_slice.length - node->text_length,
                        node->text, node->text_length) == 0);
      return 1;
    }
    if (node->op == AIGEN_REL_EXPR_STR_LIKE) {
      *result =
          aigen_rel_like_program_bytes(text, left_slice.length, node->text,
                                       node->text_length, &node->like) != 0;
      return 1;
    }
    return 0;
  }
  if (node->type == AIGEN_REL_TYPE_DATE &&
      (node->flags & AIGEN_REL_RAW_FLAG_DATE_CONST)) {
    int32_t key = 0;
    if (raw_fast_date_key(tile->base + left_slice.offset, left_slice.length,
                          &key)) {
      int comparison =
          key < node->date_key ? -1 : (key > node->date_key ? 1 : 0);
      *result = raw_compare_operation(comparison, node->op);
      return 1;
    }
  }
  int64_t value = 0;
  if (!raw_slice_value(node->type, tile->base, left_slice, &value))
    return 0;
  *result = raw_compare_i64(value, node->constant, node->op);
  return 1;
}

static int raw_eval_node(const aigen_rel_raw_program *program,
                         const aigen_raw_tile *tile, uint32_t node_index,
                         uint64_t row) {
  if (node_index >= program->node_count)
    return -1;
  const aigen_rel_raw_node *node = &program->node[node_index];
  if (node->kind == AIGEN_REL_RAW_NODE_LEAF) {
    int result = 0;
    if (!raw_field_compare(node, tile, row, &result))
      return -1;
    return result ? 1 : 0;
  }
  if (node->kind == AIGEN_REL_RAW_NODE_NOT) {
    int child = raw_eval_node(program, tile, (uint32_t)node->left, row);
    return child < 0 ? -1 : (child ? 0 : 1);
  }
  int left = raw_eval_node(program, tile, (uint32_t)node->left, row);
  if (node->kind == AIGEN_REL_RAW_NODE_AND) {
    if (left == 0)
      return 0;
    int right = raw_eval_node(program, tile, (uint32_t)node->right, row);
    if (right == 0)
      return 0;
    return left < 0 || right < 0 ? -1 : 1;
  }
  if (left == 1)
    return 1;
  int right = raw_eval_node(program, tile, (uint32_t)node->right, row);
  if (right == 1)
    return 1;
  return left < 0 || right < 0 ? -1 : 0;
}

static int raw_eval_row(const aigen_rel_raw_program *program,
                        const aigen_raw_tile *tile, uint64_t row) {
  if (!program->supported)
    return -1;
  if (program->flat_all) {
    int unknown = 0;
    int32_t cached_col = -1;
    int32_t cached_key = 0;
    int cached_ok = 0;
    for (uint32_t index = 0; index < program->flat_count; ++index) {
      const aigen_rel_raw_node *leaf =
          &program->node[program->flat_child[index]];
      if (leaf->kind == AIGEN_REL_RAW_NODE_LEAF &&
          leaf->type == AIGEN_REL_TYPE_DATE &&
          !(leaf->flags & AIGEN_REL_RAW_FLAG_RIGHT_COLUMN) &&
          (leaf->flags & AIGEN_REL_RAW_FLAG_DATE_CONST)) {
        if (leaf->left != cached_col) {
          const aigen_raw_slice *slices = tile->data[leaf->left];
          cached_col = leaf->left;
          uint64_t slice_offset = 0;
          uint32_t slice_length = 0;
          if (slices)
            raw_unpack_slice(&slices[row], &slice_offset, &slice_length);
          cached_ok =
              slices && raw_fast_date_key(tile->base + slice_offset,
                                          slice_length, &cached_key);
          if (!cached_ok) {
            int result = 0;
            if (!raw_field_compare(leaf, tile, row, &result)) {
              unknown = 1;
              cached_col = -1;
              continue;
            }
            if (!result)
              return 0;
            cached_col = -1;
            continue;
          }
        }
        int comparison =
            cached_key < leaf->date_key ? -1
                                        : (cached_key > leaf->date_key ? 1
                                                                       : 0);
        if (!raw_compare_operation(comparison, leaf->op))
          return 0;
        continue;
      }
      int result = 0;
      if (!raw_field_compare(leaf, tile, row, &result)) {
        unknown = 1;
        continue;
      }
      if (!result)
        return 0;
    }
    return unknown ? -1 : 1;
  }
  return raw_eval_node(program, tile, (uint32_t)program->root, row);
}

void aigen_rel_raw_context_init(aigen_rel_raw_context *context,
                                const aigen_rel_raw_program *programs,
                                uint32_t program_count,
                                const aigen_rel_node *scan_spec) {
  memset(context, 0, sizeof(*context));
  context->programs = programs;
  context->program_count = program_count;
  context->scan_spec = scan_spec;
  for (uint32_t index = 0; index < program_count; ++index)
    context->column_mask |= programs[index].column_mask;
}

int aigen_rel_raw_context_filter(void *raw_context, const char *base,
                                 const aigen_raw_slice *columns) {
  aigen_rel_raw_context *context = raw_context;
  if (!context || !context->programs || !columns)
    return 0;
  if (context->columns != columns || context->base != base) {
    context->columns = columns;
    context->base = base;
    for (uint32_t column = 0; column < AIGEN_REL_MAX_COLUMNS; ++column)
      context->data[column] =
          (context->column_mask & (1u << column)) != 0 ? &columns[column]
                                                       : NULL;
    context->tile.rows = 1;
    context->tile.base = base;
    context->tile.data = (const void *const *)context->data;
  }
  for (uint32_t index = 0; index < context->program_count; ++index) {
    int value = raw_eval_row(&context->programs[index], &context->tile, 0);
    if (value == 0)
      return 0;
    if (value < 0)
      context->unknown_rows++;
  }
  return 1;
}

int aigen_rel_raw_select(const aigen_rel_raw_program *program,
                         const aigen_rel_node *scan_spec,
                         const aigen_raw_tile *tile,
                         const uint64_t *input_rows, uint64_t input_count,
                         uint64_t *output_rows, uint64_t *output_count,
                         uint64_t *unknown_count) {
  (void)scan_spec;
  if (!program || !tile || !output_rows || !output_count)
    return 0;
  if (!program->supported)
    return 0;
  uint64_t count = input_rows ? input_count : tile->rows;
  uint64_t selected = 0;
  uint64_t unknown = 0;
  for (uint64_t index = 0; index < count; ++index) {
    uint64_t row = input_rows ? input_rows[index] : index;
    if (row >= tile->rows)
      return 0;
    int value = raw_eval_row(program, tile, row);
    if (value != 0)
      output_rows[selected++] = row;
    if (value < 0)
      unknown++;
  }
  *output_count = selected;
  if (unknown_count)
    *unknown_count = unknown;
  return 1;
}
