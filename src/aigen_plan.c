// Plan validation, group indexing and the reference aggregator.
//
// This is the oracle side of the project: it defines what a plan means in plain
// C, so the generated kernel has something to be wrong against. Every rule here
// is checked before code generation, which keeps codegen free of "this cannot
// happen" branches.

#include "aigen.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static aigen_status fail(char *err, size_t errlen, const char *message) {
  if (err != NULL && errlen > 0)
    snprintf(err, errlen, "%s", message);
  return AIGEN_INVALID;
}

const char *aigen_aggregate_name(aigen_aggregate_kind kind) {
  switch (kind) {
  case AIGEN_AGG_SUM:
    return "sum";
  case AIGEN_AGG_COUNT:
    return "count";
  case AIGEN_AGG_AVG:
    return "avg";
  }
  return "unknown";
}

int aigen_strategy_is_hash(aigen_strategy strategy) {
  return strategy == AIGEN_STRATEGY_HASH_GROUP ||
         strategy == AIGEN_STRATEGY_HASH_VEC4;
}

const char *aigen_strategy_name(aigen_strategy strategy) {
  switch (strategy) {
  case AIGEN_STRATEGY_SCALAR:
    return "scalar";
  case AIGEN_STRATEGY_BRANCHLESS:
    return "branchless";
  case AIGEN_STRATEGY_UNROLL4:
    return "unroll4";
  case AIGEN_STRATEGY_MASKED_SIMD:
    return "masked_simd";
  case AIGEN_STRATEGY_PREFILTER:
    return "prefilter";
  case AIGEN_STRATEGY_PIPELINED:
    return "pipelined";
  case AIGEN_STRATEGY_VEC4:
    return "vec4";
  case AIGEN_STRATEGY_HASH_GROUP:
    return "hash_group";
  case AIGEN_STRATEGY_HASH_VEC4:
    return "hash_vec4";
  case AIGEN_STRATEGY_LOCAL_PARTIAL:
    return "local_partial";
  }
  return "unknown";
}

int aigen_strategy_parse(const char *name, aigen_strategy *out) {
  if (name == NULL || out == NULL)
    return 0;
  if (strcmp(name, "scalar") == 0) {
    *out = AIGEN_STRATEGY_SCALAR;
    return 1;
  }
  if (strcmp(name, "branchless") == 0) {
    *out = AIGEN_STRATEGY_BRANCHLESS;
    return 1;
  }
  if (strcmp(name, "unroll4") == 0) {
    *out = AIGEN_STRATEGY_UNROLL4;
    return 1;
  }
  if (strcmp(name, "masked_simd") == 0) {
    *out = AIGEN_STRATEGY_MASKED_SIMD;
    return 1;
  }
  if (strcmp(name, "prefilter") == 0) {
    *out = AIGEN_STRATEGY_PREFILTER;
    return 1;
  }
  if (strcmp(name, "pipelined") == 0) {
    *out = AIGEN_STRATEGY_PIPELINED;
    return 1;
  }
  if (strcmp(name, "vec4") == 0) {
    *out = AIGEN_STRATEGY_VEC4;
    return 1;
  }
  if (strcmp(name, "hash_group") == 0) {
    *out = AIGEN_STRATEGY_HASH_GROUP;
    return 1;
  }
  if (strcmp(name, "hash_vec4") == 0) {
    *out = AIGEN_STRATEGY_HASH_VEC4;
    return 1;
  }
  if (strcmp(name, "local_partial") == 0) {
    *out = AIGEN_STRATEGY_LOCAL_PARTIAL;
    return 1;
  }
  return 0;
}

const char *aigen_comparison_name(aigen_comparison op) {
  switch (op) {
  case AIGEN_CMP_LE:
    return "<=";
  case AIGEN_CMP_LT:
    return "<";
  case AIGEN_CMP_GE:
    return ">=";
  case AIGEN_CMP_GT:
    return ">";
  case AIGEN_CMP_EQ:
    return "==";
  }
  return "?";
}

const char *aigen_expr_name(aigen_expr_kind kind) {
  switch (kind) {
  case AIGEN_EXPR_COLUMN:
    return "column";
  case AIGEN_EXPR_CONST:
    return "const";
  case AIGEN_EXPR_ADD:
    return "add";
  case AIGEN_EXPR_SUB:
    return "sub";
  case AIGEN_EXPR_MUL:
    return "mul";
  case AIGEN_EXPR_DIV:
    return "div";
  }
  return "unknown";
}

/* Predicates are positional: the kernel's predicate i must read layout column i,
 * even when two predicates share a column. Deduplicating here would shift the
 * mapping and silently test the wrong column (that bug dropped every Q6 row). */
static aigen_status append_column(aigen_column_layout *layout,
                                  const aigen_column *column) {
  if (layout->count == AIGEN_MAX_COLUMNS)
    return AIGEN_INVALID;
  layout->columns[layout->count++] = column;
  return AIGEN_OK;
}

static aigen_status add_column(aigen_column_layout *layout,
                               const aigen_dataset *dataset, const char *name,
                               char *err, size_t errlen) {
  const aigen_column *column;
  size_t index;
  if (name == NULL || name[0] == '\0')
    return fail(err, errlen, "plan references a column without a name");
  for (index = 0; index < layout->count; ++index)
    if (strcmp(layout->columns[index]->name, name) == 0)
      return AIGEN_OK;
  if (layout->count == AIGEN_MAX_COLUMNS)
    return fail(err, errlen, "plan references more columns than the ABI allows");
  column = aigen_dataset_column(dataset, name);
  if (column == NULL) {
    if (err != NULL && errlen > 0)
      snprintf(err, errlen, "dataset has no column named %s", name);
    return AIGEN_INVALID;
  }
  layout->columns[layout->count++] = column;
  return AIGEN_OK;
}

static aigen_status walk_expr(const aigen_expr *expr,
                              aigen_column_layout *layout,
                              const aigen_dataset *dataset, int depth,
                              char *err, size_t errlen) {
  if (expr == NULL)
    return fail(err, errlen, "aggregate expression is null");
  if (depth > 8)
    return fail(err, errlen, "aggregate expression is nested too deeply");
  switch (expr->kind) {
  case AIGEN_EXPR_CONST:
    return AIGEN_OK;
  case AIGEN_EXPR_COLUMN: {
    const aigen_column *column = aigen_dataset_column(dataset, expr->column);
    if (column == NULL) {
      if (err != NULL && errlen > 0)
        snprintf(err, errlen, "dataset has no column named %s",
                 expr->column != NULL ? expr->column : "(null)");
      return AIGEN_INVALID;
    }
    if (column->type != AIGEN_TYPE_F64) {
      if (err != NULL && errlen > 0)
        snprintf(err, errlen, "expression column %s is not f64", expr->column);
      return AIGEN_INVALID;
    }
    return add_column(layout, dataset, expr->column, err, errlen);
  }
  case AIGEN_EXPR_ADD:
  case AIGEN_EXPR_SUB:
  case AIGEN_EXPR_MUL:
  case AIGEN_EXPR_DIV: {
    aigen_status status = walk_expr(expr->left, layout, dataset, depth + 1, err,
                                    errlen);
    if (status != AIGEN_OK)
      return status;
    return walk_expr(expr->right, layout, dataset, depth + 1, err, errlen);
  }
  }
  return fail(err, errlen, "unknown expression node");
}

aigen_status aigen_plan_validate(const aigen_plan *plan,
                                 const aigen_dataset *dataset,
                                 aigen_column_layout *layout, char *err,
                                 size_t errlen) {
  uint32_t domain = 1;
  size_t index;
  int open_domain = 0;

  if (plan == NULL || dataset == NULL || layout == NULL)
    return fail(err, errlen, "plan, dataset and layout are required");
  memset(layout, 0, sizeof *layout);

  if (plan->predicate_count == 0 ||
      plan->predicate_count > AIGEN_MAX_PREDICATES)
    return fail(err, errlen, "plan needs 1..4 predicates");
  if (plan->group_key_count > AIGEN_MAX_GROUP_KEYS)
    return fail(err, errlen, "plan has too many group keys");
  if (plan->group_key_count == 0 && plan->group_capacity != 1)
    return fail(err, errlen,
                "a plan without group keys produces exactly one group");
  if (plan->aggregate_count == 0 ||
      plan->aggregate_count > AIGEN_MAX_AGGREGATES)
    return fail(err, errlen, "plan needs 1..8 aggregates");

  /* Predicates first, in declaration order: the kernel's layout contract. */
  for (index = 0; index < plan->predicate_count; ++index) {
    const aigen_predicate *predicate = &plan->predicates[index];
    const aigen_column *column =
        aigen_dataset_column(dataset, predicate->column);
    if (column == NULL)
      return fail(err, errlen, "dataset has no predicate column");
    if (column->type != AIGEN_TYPE_I32 && column->type != AIGEN_TYPE_I8 &&
        column->type != AIGEN_TYPE_F64)
      return fail(err, errlen, "predicate column has an unusable type");
    if (predicate->op < AIGEN_CMP_LE || predicate->op > AIGEN_CMP_EQ)
      return fail(err, errlen, "unknown predicate comparison");
    /* The kernel ABI carries integer thresholds as i32, so a plan that would
     * truncate one is refused here instead of comparing against a different
     * value. */
    if (column->type != AIGEN_TYPE_F64 &&
        (predicate->value_int < INT32_MIN || predicate->value_int > INT32_MAX))
      return fail(err, errlen, "predicate threshold does not fit in i32");
    {
      const aigen_column *predicate_column =
          aigen_dataset_column(dataset, predicate->column);
      if (append_column(layout, predicate_column) != AIGEN_OK)
        return fail(err, errlen,
                    "plan references more columns than the ABI allows");
    }
  }
  layout->predicate_count = plan->predicate_count;

  for (index = 0; index < plan->group_key_count; ++index) {
    const aigen_group_key *key = &plan->group_keys[index];
    const aigen_column *column = aigen_dataset_column(dataset, key->column);
    if (column == NULL)
      return fail(err, errlen, "dataset has no group-key column");
    if (column->type != AIGEN_TYPE_I8)
      return fail(err, errlen, "group keys must be i8 columns");
    if (key->value_count == 0) {
      /* Open domain: only the hash strategy can group it, and the table lives
       * in the kernel ABI (64 slots, one reserved as the empty marker). */
      if (plan->strategy != AIGEN_STRATEGY_HASH_GROUP &&
          plan->strategy != AIGEN_STRATEGY_HASH_VEC4 &&
      plan->strategy != AIGEN_STRATEGY_LOCAL_PARTIAL)
        return fail(err, errlen,
                    "a group key without a declared domain requires a hash "
                    "strategy");
      if (key->values != NULL)
        return fail(err, errlen,
                    "an open group key must not declare values");
      open_domain = 1;
      /* The key column still has to reach the layout: the kernel reads it. */
      if (add_column(layout, dataset, key->column, err, errlen) != AIGEN_OK)
        return AIGEN_INVALID;
      continue;
    }
    if (plan->strategy == AIGEN_STRATEGY_HASH_GROUP ||
        plan->strategy == AIGEN_STRATEGY_HASH_VEC4)
      return fail(err, errlen,
                  "the hash strategies are for open domains; this key "
                  "declares values");
    if (key->values == NULL || key->value_count > 16)
      return fail(err, errlen, "group key needs 1..16 declared values");
    /* Values must be distinct: a repeated value would give two codes for one
     * byte and make the group index ambiguous. */
    {
      size_t left;
      size_t right;
      for (left = 0; left < key->value_count; ++left) {
        for (right = left + 1; right < key->value_count; ++right) {
          if (key->values[left] == key->values[right])
            return fail(err, errlen,
                        "group key declares the same value twice");
        }
        if (key->values[left] == '\0')
          return fail(err, errlen, "group key value must not be NUL");
      }
    }
    if (domain * key->value_count > AIGEN_MAX_GROUPS)
      return fail(err, errlen, "group domain exceeds the ABI limit");
    domain *= (uint32_t)key->value_count;
    if (add_column(layout, dataset, key->column, err, errlen) != AIGEN_OK)
      return AIGEN_INVALID;
  }

  if (open_domain) {
    /* The table is the ABI array; one slot is the empty marker, and the
     * branchless strategies need one more for discarded rows. */
    if (plan->group_capacity == 0 || plan->group_capacity > AIGEN_MAX_GROUPS - 2)
      return fail(err, errlen,
                  "an open-domain plan needs a table capacity in 1..62");
    if (plan->strategy == AIGEN_STRATEGY_MASKED_SIMD ||
        plan->strategy == AIGEN_STRATEGY_PREFILTER ||
        plan->strategy == AIGEN_STRATEGY_PIPELINED)
      return fail(err, errlen,
                  "this strategy has no open-domain implementation");
    for (index = 0; index < plan->aggregate_count; ++index) {
      const aigen_aggregate *aggregate = &plan->aggregates[index];
      if (aggregate->kind == AIGEN_AGG_COUNT)
        continue;
      if (walk_expr(aggregate->value, layout, dataset, 0, err, errlen) !=
          AIGEN_OK)
        return AIGEN_INVALID;
    }
    return AIGEN_OK;
  }
  if (plan->group_key_count == 0)
    domain = 1;
  if (plan->group_capacity < domain)
    return fail(err, errlen,
                "group capacity is smaller than the declared domain");
  if (plan->group_capacity > AIGEN_MAX_GROUPS)
    return fail(err, errlen, "group capacity exceeds the ABI limit");
  /* Branchless strategies write discarded rows into slot `group_capacity`. */
  if (plan->group_capacity + 1 > AIGEN_MAX_GROUPS)
    return fail(err, errlen,
                "group capacity leaves no discarded slot for branchless "
                "accumulation");
  /* The pipelined strategy holds two accumulator blocks in the same table. */
  if (plan->strategy == AIGEN_STRATEGY_PIPELINED &&
      2 * plan->group_capacity + 1 > AIGEN_MAX_GROUPS)
    return fail(err, errlen,
                "group capacity leaves no room for two accumulator blocks");
  if (plan->strategy != AIGEN_STRATEGY_SCALAR &&
      plan->strategy != AIGEN_STRATEGY_BRANCHLESS &&
      plan->strategy != AIGEN_STRATEGY_UNROLL4 &&
      plan->strategy != AIGEN_STRATEGY_MASKED_SIMD &&
      plan->strategy != AIGEN_STRATEGY_PREFILTER &&
      plan->strategy != AIGEN_STRATEGY_PIPELINED &&
      plan->strategy != AIGEN_STRATEGY_VEC4 &&
      plan->strategy != AIGEN_STRATEGY_HASH_VEC4 &&
      plan->strategy != AIGEN_STRATEGY_LOCAL_PARTIAL)
    return fail(err, errlen, "unknown code generation strategy");

  for (index = 0; index < plan->aggregate_count; ++index) {
    const aigen_aggregate *aggregate = &plan->aggregates[index];
    if (aggregate->kind != AIGEN_AGG_SUM && aggregate->kind != AIGEN_AGG_COUNT &&
        aggregate->kind != AIGEN_AGG_AVG)
      return fail(err, errlen, "unknown aggregate kind");
    if (aggregate->kind == AIGEN_AGG_COUNT)
      continue;
    if (walk_expr(aggregate->value, layout, dataset, 0, err, errlen) !=
        AIGEN_OK)
      return AIGEN_INVALID;
  }
  return AIGEN_OK;
}

static int32_t key_code(const aigen_group_key *key, unsigned char value) {
  size_t index;
  if (key->values == NULL)
    return -1;
  for (index = 0; index < key->value_count; ++index)
    if ((unsigned char)key->values[index] == value)
      return (int32_t)index;
  return -1;
}

uint32_t aigen_group_index(const aigen_plan *plan, const unsigned char *bytes) {
  uint32_t domain = 1;
  uint32_t group = 0;
  size_t index;
  if (plan == NULL || bytes == NULL)
    return UINT32_MAX;
  for (index = 0; index < plan->group_key_count; ++index) {
    const int32_t code = key_code(&plan->group_keys[index], bytes[index]);
    if (code < 0)
      return UINT32_MAX;
    group += (uint32_t)code * domain;
    domain *= (uint32_t)plan->group_keys[index].value_count;
  }
  return group >= plan->group_capacity ? UINT32_MAX : group;
}

/* Evaluate the plan's expression for one row. Column values are read through
 * the layout so the reference and the generator see the same order. */
static double evaluate(const aigen_expr *expr, const aigen_column_layout *layout,
                       const aigen_dataset *dataset, uint64_t row) {
  if (expr->kind == AIGEN_EXPR_CONST)
    return expr->constant;
  if (expr->kind == AIGEN_EXPR_COLUMN) {
    size_t index;
    for (index = 0; index < layout->count; ++index) {
      if (strcmp(layout->columns[index]->name, expr->column) == 0) {
        const double *values =
            aigen_column_bytes(dataset, layout->columns[index]);
        return values[row];
      }
    }
    return 0.0; /* validation rejected this plan before it ran */
  }
  {
    const double left = evaluate(expr->left, layout, dataset, row);
    const double right = evaluate(expr->right, layout, dataset, row);
    switch (expr->kind) {
    case AIGEN_EXPR_ADD:
      return left + right;
    case AIGEN_EXPR_SUB:
      return left - right;
    case AIGEN_EXPR_MUL:
      return left * right;
    case AIGEN_EXPR_DIV:
      return right == 0.0 ? 0.0 : left / right;
    default:
      return 0.0;
    }
  }
}

/* Pack up to four one-byte key columns into a table key. Zero is the empty
 * marker, so a packed zero is remapped; collision with a real key is possible
 * only if that key is 0xFFFFFFFF, which a byte string cannot produce. */
uint32_t aigen_key_pack(const aigen_plan *plan, const unsigned char *bytes) {
  uint32_t key = 0;
  size_t index;
  for (index = 0; index < plan->group_key_count; ++index)
    key |= (uint32_t)bytes[index] << (8 * index);
  return key == 0 ? 0xFFFFFFFFu : key;
}

/* Evaluate one predicate for one row, using the column's own type. */
static int predicate_holds(const aigen_column *column,
                           const aigen_dataset *dataset,
                           const aigen_predicate *predicate, uint64_t row) {
  const void *bytes = aigen_column_bytes(dataset, column);
  double left;
  double right;
  if (column->type == AIGEN_TYPE_F64) {
    left = ((const double *)bytes)[row];
    right = predicate->value_f64;
  } else if (column->type == AIGEN_TYPE_I32) {
    left = (double)((const int32_t *)bytes)[row];
    right = (double)predicate->value_int;
  } else {
    left = (double)((const int8_t *)bytes)[row];
    right = (double)predicate->value_int;
  }
  switch (predicate->op) {
  case AIGEN_CMP_LE:
    return left <= right;
  case AIGEN_CMP_LT:
    return left < right;
  case AIGEN_CMP_GE:
    return left >= right;
  case AIGEN_CMP_GT:
    return left > right;
  case AIGEN_CMP_EQ:
    return left == right;
  }
  return 0;
}

/* Open-domain reference: a linear-probed table over observed keys, exactly the
 * semantics the generated kernel implements, then sorted by key. */
static aigen_status reference_open(const aigen_plan *plan,
                                   const aigen_dataset *dataset,
                                   aigen_column_layout *layout,
                                   aigen_result *out) {
  uint32_t keys[AIGEN_MAX_GROUPS] = {0};
  double sums[AIGEN_MAX_GROUPS][AIGEN_MAX_AGGREGATES] = {{0}};
  uint64_t counts[AIGEN_MAX_GROUPS] = {0};
  const uint32_t capacity = plan->group_capacity;
  unsigned char key_bytes[AIGEN_MAX_GROUP_KEYS];
  uint64_t row;

  for (row = 0; row < dataset->rows; ++row) {
    uint32_t key;
    uint32_t slot;
    size_t index;
    int keep = 1;
    for (index = 0; index < layout->predicate_count; ++index)
      if (!predicate_holds(layout->columns[index], dataset,
                           &plan->predicates[index], row)) {
        keep = 0;
        break;
      }
    if (!keep)
      continue;
    for (index = 0; index < plan->group_key_count; ++index) {
      size_t column;
      for (column = 0; column < layout->count; ++column)
        if (strcmp(layout->columns[column]->name,
                   plan->group_keys[index].column) == 0) {
          key_bytes[index] =
              ((const unsigned char *)
                   aigen_column_bytes(dataset, layout->columns[column]))[row];
          break;
        }
    }
    key = aigen_key_pack(plan, key_bytes);
    slot = key % capacity;
    while (keys[slot] != 0 && keys[slot] != key)
      slot = (slot + 1) % capacity;
    if (keys[slot] == 0) {
      keys[slot] = key;
      counts[slot] = 0;
      for (index = 0; index < AIGEN_MAX_AGGREGATES; ++index)
        sums[slot][index] = 0.0;
    }
    counts[slot] += 1;
    for (index = 0; index < plan->aggregate_count; ++index) {
      const aigen_aggregate *aggregate = &plan->aggregates[index];
      if (aggregate->kind == AIGEN_AGG_COUNT)
        continue;
      sums[slot][index] += evaluate(aggregate->value, layout, dataset, row);
    }
  }

  out->group_count = 0;
  out->grouped_rows = 0;
  {
    uint32_t slot;
    for (slot = 0; slot < capacity; ++slot) {
      aigen_group_result entry;
      if (keys[slot] == 0)
        continue;
      memset(&entry, 0, sizeof entry);
      entry.group = out->group_count;
      entry.key = keys[slot];
      entry.count = counts[slot];
      memcpy(entry.sums, sums[slot], sizeof entry.sums);
      out->rows[out->group_count++] = entry;
      out->grouped_rows += counts[slot];
    }
  }
  /* Canonical order: by key, so a digest does not depend on table layout, and
   * the row index is the group number on both sides of the comparison. */
  {
    uint32_t left;
    for (left = 0; left + 1 < out->group_count; ++left) {
      uint32_t right;
      for (right = left + 1; right < out->group_count; ++right) {
        if (out->rows[right].key < out->rows[left].key) {
          aigen_group_result swap = out->rows[left];
          out->rows[left] = out->rows[right];
          out->rows[right] = swap;
        }
      }
    }
    for (left = 0; left < out->group_count; ++left)
      out->rows[left].group = left;
  }
  return AIGEN_OK;
}

aigen_status aigen_reference_run(const aigen_plan *plan,
                                 const aigen_dataset *dataset,
                                 aigen_result *out, char *err, size_t errlen) {
  aigen_column_layout layout;
  aigen_status status;
  uint64_t row;
  unsigned char key_bytes[AIGEN_MAX_GROUP_KEYS];
  size_t index;

  if (plan == NULL || dataset == NULL || out == NULL)
    return fail(err, errlen, "plan, dataset and result are required");
  memset(out, 0, sizeof *out);
  status = aigen_plan_validate(plan, dataset, &layout, err, errlen);
  if (status != AIGEN_OK)
    return status;
  if (aigen_strategy_is_hash(plan->strategy))
    return reference_open(plan, dataset, &layout, out);

  for (row = 0; row < dataset->rows; ++row) {
    uint32_t group;

    /* Every predicate column is at the front of the layout, in plan order. */
    {
      int keep = 1;
      for (index = 0; index < layout.predicate_count; ++index) {
        const aigen_column *column = layout.columns[index];
        const aigen_predicate *predicate = &plan->predicates[index];
        if (!predicate_holds(column, dataset, predicate, row)) {
          keep = 0;
          break;
        }
      }
      if (!keep)
        continue;
    }

    for (index = 0; index < plan->group_key_count; ++index) {
      size_t column_index;
      for (column_index = 0; column_index < layout.count; ++column_index) {
        if (strcmp(layout.columns[column_index]->name,
                   plan->group_keys[index].column) == 0) {
          key_bytes[index] =
              ((const unsigned char *)
                   aigen_column_bytes(dataset, layout.columns[column_index]))[row];
          break;
        }
      }
    }
    group = plan->group_key_count == 0 ? 0 : aigen_group_index(plan, key_bytes);
    if (group == UINT32_MAX) {
      out->ungrouped_rows += 1;
      continue;
    }
    out->grouped_rows += 1;
    out->rows[group].group = group;
    out->rows[group].count += 1;
    for (index = 0; index < plan->aggregate_count; ++index) {
      const aigen_aggregate *aggregate = &plan->aggregates[index];
      if (aggregate->kind == AIGEN_AGG_COUNT)
        continue;
      out->rows[group].sums[index] +=
          evaluate(aggregate->value, &layout, dataset, row);
    }
  }

  /* Compact to ascending group order so digests do not depend on holes. */
  {
    uint32_t write = 0;
    uint32_t read;
    for (read = 0; read < plan->group_capacity; ++read) {
      if (out->rows[read].count == 0)
        continue;
      if (write != read)
        out->rows[write] = out->rows[read];
      out->rows[write].key = out->rows[write].group;
      write += 1;
    }
    out->group_count = write;
  }
  return AIGEN_OK;
}

int aigen_result_close(const aigen_result *a, const aigen_result *b,
                       double relative_tolerance) {
  uint32_t index;
  size_t slot;
  if (a == NULL || b == NULL)
    return 0;
  if (a->group_count != b->group_count || a->grouped_rows != b->grouped_rows)
    return 0;
  for (index = 0; index < a->group_count; ++index) {
    if (a->rows[index].group != b->rows[index].group ||
        a->rows[index].key != b->rows[index].key ||
        a->rows[index].count != b->rows[index].count)
      return 0;
    for (slot = 0; slot < AIGEN_MAX_AGGREGATES; ++slot) {
      const double left = a->rows[index].sums[slot];
      const double right = b->rows[index].sums[slot];
      const double scale =
          fabs(left) > fabs(right) ? fabs(left) : fabs(right);
      if (fabs(left - right) >
          relative_tolerance * (scale > 0.0 ? scale : 1.0))
        return 0;
    }
  }
  return 1;
}

static uint64_t fnv1a64(uint64_t hash, const void *data, size_t length) {
  const unsigned char *bytes = data;
  size_t index;
  for (index = 0; index < length; ++index) {
    hash ^= bytes[index];
    hash *= 0x100000001b3ull;
  }
  return hash;
}

uint64_t aigen_result_digest(const aigen_result *result) {
  uint64_t hash = 0xcbf29ce484222325ull;
  uint32_t index;
  if (result == NULL)
    return 0;
  hash = fnv1a64(hash, &result->group_count, sizeof result->group_count);
  hash = fnv1a64(hash, &result->grouped_rows, sizeof result->grouped_rows);
  for (index = 0; index < result->group_count; ++index) {
    hash = fnv1a64(hash, &result->rows[index].group,
                   sizeof result->rows[index].group);
    hash = fnv1a64(hash, &result->rows[index].key,
                   sizeof result->rows[index].key);
    hash = fnv1a64(hash, &result->rows[index].count,
                   sizeof result->rows[index].count);
    hash = fnv1a64(hash, result->rows[index].sums,
                   sizeof result->rows[index].sums);
  }
  return hash;
}
