// Join validation, the reference implementation, and the answer digest.
//
// The reference is the oracle: the same build/probe hash join written for
// correctness. The generated kernel has to agree with it before any timing means
// anything.

#include "aigen_join.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(__SSE2__) && !defined(__FILC__)
#include <emmintrin.h>
#endif

static aigen_status fail(char *err, size_t errlen, const char *message) {
  if (err != NULL && errlen > 0)
    snprintf(err, errlen, "%s", message);
  return AIGEN_INVALID;
}

static const aigen_column *column_of(const aigen_dataset *dataset,
                                     const char *name, char *err,
                                     size_t errlen) {
  const aigen_column *column;
  if (name == NULL || name[0] == '\0') {
    fail(err, errlen, "join plan references a column without a name");
    return NULL;
  }
  column = aigen_dataset_column(dataset, name);
  if (column == NULL && err != NULL && errlen > 0)
    snprintf(err, errlen, "dataset %s has no column %s",
             dataset->path != NULL ? dataset->path : "(unnamed)", name);
  return column;
}

/* Probe-side expression: collects the f64 columns it reads into the layout. */
static aigen_status walk_expr(const aigen_expr *expr,
                              const aigen_dataset *probe,
                              aigen_join_layout *layout, int depth, char *err,
                              size_t errlen) {
  size_t index;
  if (expr == NULL)
    return fail(err, errlen, "aggregate expression is null");
  if (depth > 8)
    return fail(err, errlen, "aggregate expression is nested too deeply");
  if (expr->kind == AIGEN_EXPR_CONST)
    return AIGEN_OK;
  if (expr->kind == AIGEN_EXPR_COLUMN) {
    const aigen_column *column = column_of(probe, expr->column, err, errlen);
    if (column == NULL)
      return AIGEN_INVALID;
    if (column->type != AIGEN_TYPE_F64)
      return fail(err, errlen, "join aggregate columns must be f64");
    for (index = 0; index < layout->probe_column_count; ++index)
      if (strcmp(layout->probe_columns[index]->name, expr->column) == 0)
        return AIGEN_OK;
    if (layout->probe_column_count == AIGEN_MAX_COLUMNS)
      return fail(err, errlen, "join aggregate reads too many columns");
    layout->probe_columns[layout->probe_column_count++] = column;
    return AIGEN_OK;
  }
  if (expr->kind != AIGEN_EXPR_ADD && expr->kind != AIGEN_EXPR_SUB &&
      expr->kind != AIGEN_EXPR_MUL && expr->kind != AIGEN_EXPR_DIV)
    return fail(err, errlen, "unknown expression node in join aggregate");
  if (walk_expr(expr->left, probe, layout, depth + 1, err, errlen) != AIGEN_OK)
    return AIGEN_INVALID;
  return walk_expr(expr->right, probe, layout, depth + 1, err, errlen);
}

static double load_scalar(const aigen_dataset *dataset,
                          const aigen_column *column, uint64_t row);
static int predicate_holds(const aigen_dataset *dataset,
                           const aigen_column *column,
                           const aigen_column *rhs_column,
                           const aigen_predicate *predicate, uint64_t row);

/* Sorted merge admission: both key columns must already be ordered and the
 * passing build rows must fit the caller's dense output table. The scan is
 * linear and runs only when the plan asks for sorted merge. */
static aigen_status validate_sorted_merge(const aigen_join_plan *plan,
                                          const aigen_dataset *build,
                                          const aigen_dataset *probe,
                                          const aigen_join_layout *layout,
                                          char *err, size_t errlen) {
  const int32_t *build_keys = aigen_column_bytes(build, layout->build_key);
  const int32_t *probe_keys = aigen_column_bytes(probe, layout->probe_key);
  uint64_t passing = 0;
  uint64_t row;
  size_t predicate_index;

  if (plan->slot_partition_shift != 0 ||
      plan->no_key_partition || plan->no_probe_partition ||
      plan->runtime_filter || plan->epoch_slots || plan->buffered_build ||
      plan->radix_build || plan->build_seq_slots || plan->probe_depth_one ||
      plan->batch > 1 || plan->block_predicate || plan->low_hash ||
      plan->build_prefetch_distance > 0 || plan->prefetch_distance > 0 ||
      plan->prefetch || plan->phases != AIGEN_JOIN_PHASE_BOTH)
    return fail(err, errlen,
                "sorted merge requires a plain full-pipeline plan");
  if (plan->partition_count == 0)
    return fail(err, errlen, "sorted merge needs at least one partition");
  if (plan->defer_group_accum && plan->block_pass_buffer)
    return fail(err, errlen,
                "deferred group accumulators require flushing at group end, "
                "not block-end pass buffering");
  if (plan->build_mask && !plan->merge_clean)
    return fail(err, errlen,
                "build mask compaction requires merge_clean admission");
  if (plan->build_mask_fast && !plan->build_mask)
    return fail(err, errlen,
                "fast build mask lowering requires build_mask");
  if (plan->match_mask) {
    size_t predicate_index;
    for (predicate_index = 0;
         predicate_index < layout->probe_predicate_count; ++predicate_index)
      if (layout->probe_predicates[predicate_index]->type != AIGEN_TYPE_I32 ||
          layout->probe_predicate_rhs[predicate_index] != NULL)
        return fail(err, errlen,
                    "match mask supports constant i32 probe predicates only");
  }
  if (plan->build_mask_vec) {
    size_t predicate_index;
    for (predicate_index = 0;
         predicate_index < layout->build_predicate_count; ++predicate_index)
      if (layout->build_predicate_rhs[predicate_index] != NULL)
        return fail(err, errlen,
                    "vector build mask does not support column-to-column "
                    "predicates");
  }
  for (row = 1; row < build->rows; ++row)
    if (build_keys[row] <= build_keys[row - 1])
      return fail(err, errlen,
                  "sorted merge requires strictly increasing build key");
  if (plan->merge_clean)
    for (row = 0; row < build->rows; ++row)
      if (build_keys[row] == 0)
        return fail(err, errlen,
                    "clean sorted merge requires nonzero build keys");
  for (row = 1; row < probe->rows; ++row)
    if (probe_keys[row] < probe_keys[row - 1])
      return fail(err, errlen,
                  "sorted merge requires non-decreasing probe key");
  /* Key-range ownage splits build rows into contiguous windows; each worker's
   * dense output slice must hold every passing build row in its window. */
  {
    uint32_t partition;
    for (partition = 0; partition < plan->partition_count; ++partition) {
      const uint64_t begin = (build->rows * partition) / plan->partition_count;
      const uint64_t end = (build->rows * (partition + 1)) /
                           plan->partition_count;
      passing = 0;
      for (row = begin; row < end; ++row) {
        int keep = 1;
        if (build_keys[row] == 0)
          continue;
        for (predicate_index = 0;
             predicate_index < layout->build_predicate_count;
             ++predicate_index)
          if (!predicate_holds(build, layout->build_predicates[predicate_index],
                               layout->build_predicate_rhs[predicate_index],
                               &plan->build.predicates[predicate_index], row)) {
            keep = 0;
            break;
          }
        if (keep)
          passing += 1;
      }
      if (passing > plan->table_capacity)
        return fail(err, errlen,
                    "sorted merge window build rows exceed the table slice");
    }
  }
  return AIGEN_OK;
}

uint32_t aigen_join_sums_stride(const aigen_join_plan *plan) {
  if (plan != NULL && plan->compact_sums > 0 &&
      plan->compact_sums <= AIGEN_JOIN_MAX_AGGS)
    return plan->compact_sums;
  return AIGEN_JOIN_MAX_AGGS;
}

aigen_status aigen_join_count_build_passing(const aigen_join_plan *plan,
                                            const aigen_dataset *build,
                                            const aigen_join_layout *layout,
                                            uint64_t *passing) {
  if (!plan || !build || !layout || !passing || !layout->build_key)
    return AIGEN_INVALID;
  const int32_t *keys =
      (const int32_t *)aigen_column_bytes(build, layout->build_key);
  uint64_t count = 0;
  for (uint64_t row = 0; row < build->rows; ++row) {
    if (keys[row] == 0)
      continue;
    int keep = 1;
    for (size_t predicate_index = 0;
         predicate_index < layout->build_predicate_count; ++predicate_index) {
      if (!predicate_holds(build, layout->build_predicates[predicate_index],
                           layout->build_predicate_rhs[predicate_index],
                           &plan->build.predicates[predicate_index], row)) {
        keep = 0;
        break;
      }
    }
    if (keep)
      count++;
  }
  *passing = count;
  return AIGEN_OK;
}

aigen_status aigen_join_validate(const aigen_join_plan *plan,
                                 const aigen_dataset *build,
                                 const aigen_dataset *probe,
                                 aigen_join_layout *layout, char *err,
                                 size_t errlen) {
  size_t index;
  const uint32_t capacity = plan != NULL ? plan->table_capacity : 0;

  if (plan == NULL || build == NULL || probe == NULL || layout == NULL)
    return fail(err, errlen, "plan and both datasets are required");
  memset(layout, 0, sizeof *layout);
  if (plan->compact_counts && probe->rows > UINT32_MAX)
    return fail(err, errlen, "compact counts require at most UINT32_MAX probe rows");
  if (plan->buffered_build &&
      (plan->partition_count <= 1 || plan->slot_partition_shift < 4 ||
       plan->slot_partition_shift >= 32 || plan->radix_build ||
       plan->build_seq_slots || plan->build_prefetch_distance ||
       plan->runtime_filter || plan->epoch_slots))
    return fail(err, errlen, "buffered build requires plain slot-range ownership");
  if (plan->runtime_filter && plan->bloom_bits != 0 &&
      ((plan->bloom_bits & (plan->bloom_bits - 1u)) != 0 ||
       plan->bloom_bits < (plan->blocked_bloom ? 64u : 8u)))
    return fail(err, errlen,
                "runtime filter bloom bits must be a power of two and fit the mode");
  if (plan->bitmap_filter && (!plan->runtime_filter || plan->bloom_bits == 0 ||
                              plan->blocked_bloom))
    return fail(err, errlen,
                "bitmap filter needs runtime_filter, bloom_bits and no blocked bloom");
  if (plan->block_predicate && plan->batch > 1)
    return fail(err, errlen,
                "block predicate requires the scalar probe batch");
  if (plan->sorted_merge && plan->compact_sums > AIGEN_JOIN_MAX_AGGS)
    return fail(err, errlen, "compact sums exceeds the aggregate bound");
  if (plan->aggregate_count == 0 ||
      plan->aggregate_count > AIGEN_JOIN_MAX_AGGS)
    return fail(err, errlen, "join needs 1..4 aggregates");
  if (plan->carried_count > AIGEN_JOIN_MAX_CARRIED)
    return fail(err, errlen, "join carries at most two build columns");
  if (capacity < 1024 || (capacity & (capacity - 1)) != 0)
    return fail(err, errlen,
                "join table capacity must be a power of two of at least 1024");
  if (plan->build.predicate_count > AIGEN_MAX_PREDICATES ||
      plan->probe.predicate_count > AIGEN_MAX_PREDICATES)
    return fail(err, errlen, "join side declares too many predicates");

  layout->build_key = column_of(build, plan->build.key_column, err, errlen);
  if (layout->build_key == NULL)
    return AIGEN_INVALID;
  if (layout->build_key->type != AIGEN_TYPE_I32)
    return fail(err, errlen, "build join key must be an i32 column");
  layout->probe_key = column_of(probe, plan->probe.key_column, err, errlen);
  if (layout->probe_key == NULL)
    return AIGEN_INVALID;
  if (layout->probe_key->type != AIGEN_TYPE_I32)
    return fail(err, errlen, "probe join key must be an i32 column");
  {
    const int32_t *build_key_values =
        aigen_column_bytes(build, layout->build_key);
    int64_t minimum = INT32_MAX;
    int64_t maximum = INT32_MIN;
    uint64_t row;
    for (row = 0; row < build->rows; ++row) {
      const int64_t value = build_key_values[row];
      if (value < minimum)
        minimum = value;
      if (value > maximum)
        maximum = value;
    }
    if (build->rows == 0) {
      minimum = 0;
      maximum = -1;
    }
    layout->build_key_min = minimum;
    layout->build_key_max = maximum;
    {
      const uint64_t range =
          maximum >= minimum ? (uint64_t)(maximum - minimum) + 1u : 0u;
      layout->bitmap_filter_admissible =
          maximum >= minimum &&
          range <= (uint64_t)plan->bloom_bits;
    }
  }
  if (plan->bitmap_filter && !layout->bitmap_filter_admissible)
    return fail(err, errlen,
                "bitmap filter key range exceeds bloom_bits");
  for (index = 0; index < plan->build.predicate_count; ++index) {
    const aigen_column *column =
        column_of(build, plan->build.predicates[index].column, err, errlen);
    if (column == NULL)
      return AIGEN_INVALID;
    if (plan->build.predicates[index].right_column != NULL) {
      const aigen_column *rhs =
          column_of(build, plan->build.predicates[index].right_column, err,
                    errlen);
      if (rhs == NULL)
        return AIGEN_INVALID;
      if (rhs->type != column->type ||
          (column->type != AIGEN_TYPE_I32 &&
           column->type != AIGEN_TYPE_F64))
        return fail(err, errlen,
                    "build predicate columns must share i32 or f64 type");
      layout->build_predicate_rhs[layout->build_predicate_count] = rhs;
    } else if (column->type != AIGEN_TYPE_F64 &&
               (plan->build.predicates[index].value_int < INT32_MIN ||
                plan->build.predicates[index].value_int > INT32_MAX)) {
      return fail(err, errlen,
                  "build predicate threshold does not fit in i32");
    }
    layout->build_predicates[layout->build_predicate_count++] = column;
  }
  if (plan->granule_filter) {
    const int32_t *probe_key_values =
        aigen_column_bytes(probe, layout->probe_key);
    const int32_t *build_key_values =
        aigen_column_bytes(build, layout->build_key);
    int64_t minimum = INT32_MAX;
    int64_t maximum = INT32_MIN;
    int has_keys = 0;
    uint64_t row;
    if (plan->sorted_merge || plan->batch > 1 || plan->block_predicate)
      return fail(err, errlen,
                  "granule filter requires the scalar hash probe path");
    for (row = 1; row < probe->rows; ++row)
      if (probe_key_values[row] < probe_key_values[row - 1])
        return fail(err, errlen,
                    "granule filter requires non-decreasing probe key");
    for (row = 0; row < build->rows; ++row) {
      int keep = 1;
      size_t predicate_index;
      if (build_key_values[row] == 0)
        continue;
      for (predicate_index = 0; predicate_index < layout->build_predicate_count;
           ++predicate_index)
        if (!predicate_holds(build, layout->build_predicates[predicate_index],
                             layout->build_predicate_rhs[predicate_index],
                             &plan->build.predicates[predicate_index], row)) {
          keep = 0;
          break;
        }
      if (!keep)
        continue;
      if (!has_keys || build_key_values[row] < minimum)
        minimum = build_key_values[row];
      if (!has_keys || build_key_values[row] > maximum)
        maximum = build_key_values[row];
      has_keys = 1;
    }
    layout->granule_key_min = minimum;
    layout->granule_key_max = maximum;
    layout->granule_has_keys = has_keys;
  }
  for (index = 0; index < plan->probe.predicate_count; ++index) {
    const aigen_column *column =
        column_of(probe, plan->probe.predicates[index].column, err, errlen);
    if (column == NULL)
      return AIGEN_INVALID;
    if (plan->probe.predicates[index].right_column != NULL) {
      const aigen_column *rhs =
          column_of(probe, plan->probe.predicates[index].right_column, err,
                    errlen);
      if (rhs == NULL)
        return AIGEN_INVALID;
      if (rhs->type != column->type ||
          (column->type != AIGEN_TYPE_I32 &&
           column->type != AIGEN_TYPE_F64))
        return fail(err, errlen,
                    "probe predicate columns must share i32 or f64 type");
      layout->probe_predicate_rhs[layout->probe_predicate_count] = rhs;
    } else if (column->type != AIGEN_TYPE_F64 &&
               (plan->probe.predicates[index].value_int < INT32_MIN ||
                plan->probe.predicates[index].value_int > INT32_MAX)) {
      return fail(err, errlen,
                  "probe predicate threshold does not fit in i32");
    }
    layout->probe_predicates[layout->probe_predicate_count++] = column;
  }
  for (index = 0; index < plan->carried_count; ++index) {
    const aigen_column *column =
        column_of(build, plan->carried_columns[index], err, errlen);
    if (column == NULL)
      return AIGEN_INVALID;
    if (column->type != AIGEN_TYPE_I32)
      return fail(err, errlen, "carried build columns must be i32");
    layout->carried[layout->carried_count++] = column;
  }
  for (index = 0; index < AIGEN_JOIN_MAX_AGGS; ++index)
    layout->aggregate_gate_carried[index] = -1;
  layout->aggregate_gate_count = 0;
  for (index = 0; index < plan->aggregate_count; ++index) {
    const aigen_aggregate *aggregate = &plan->aggregates[index];
    if (aggregate->kind != AIGEN_AGG_SUM && aggregate->kind != AIGEN_AGG_COUNT &&
        aggregate->kind != AIGEN_AGG_AVG)
      return fail(err, errlen, "unknown join aggregate kind");
    if (aggregate->gate_column != NULL) {
      size_t carried_index;
      if (aggregate->kind != AIGEN_AGG_SUM)
        return fail(err, errlen,
                    "carried aggregate gate supports SUM only");
      if (aggregate->gate_op < AIGEN_CMP_LE ||
          aggregate->gate_op > AIGEN_CMP_EQ)
        return fail(err, errlen, "invalid aggregate gate comparison");
      for (carried_index = 0; carried_index < layout->carried_count;
           ++carried_index) {
        if (strcmp(plan->carried_columns[carried_index],
                   aggregate->gate_column) == 0)
          break;
      }
      if (carried_index == layout->carried_count)
        return fail(err, errlen,
                    "aggregate gate column must be a carried build column");
      layout->aggregate_gate_carried[index] = (int)carried_index;
      layout->aggregate_gate_count += 1;
    }
    if (aggregate->kind == AIGEN_AGG_COUNT)
      continue;
    if (walk_expr(aggregate->value, probe, layout, 0, err, errlen) != AIGEN_OK)
      return AIGEN_INVALID;
  }
  if (plan->match_mask && !plan->sorted_merge)
    return fail(err, errlen, "match mask requires sorted merge");
  if (plan->skip_mask && !plan->sorted_merge)
    return fail(err, errlen, "skip mask requires sorted merge");
  if (plan->defer_group_accum && !plan->sorted_merge)
    return fail(err, errlen,
                "deferred group accumulators require sorted merge");
  if (plan->probe_skip_block < 0 || plan->probe_skip_block == 1 ||
      plan->probe_skip_block > 64)
    return fail(err, errlen,
                "probe skip block must be 0 or between 2 and 64 rows");
  if (plan->probe_skip_block != 0 && !plan->sorted_merge)
    return fail(err, errlen, "probe skip block requires sorted merge");
  if (plan->probe_skip_block != 0 && plan->skip_mask)
    return fail(err, errlen,
                "probe skip block excludes skip mask compaction");
  if (plan->probe_skip_binary &&
      (plan->probe_skip_block < 2 ||
       (plan->probe_skip_block & (plan->probe_skip_block - 1)) != 0))
    return fail(err, errlen,
                "binary probe skip tail requires a power-of-two probe skip "
                "block of at least 2 rows");
  if (plan->match_prefetch && !plan->probe_skip_binary)
    return fail(err, errlen,
                "match prefetch requires binary probe skip tail");
  if (plan->native_target && !plan->sorted_merge)
    return fail(err, errlen, "native target requires sorted merge");
  if (plan->wide_skip && !plan->skip_mask)
    return fail(err, errlen, "wide skip requires skip mask");
  if (plan->fused_skip_match &&
      (!plan->sorted_merge || !plan->skip_mask || !plan->wide_skip ||
       !plan->match_mask))
    return fail(err, errlen,
                "fused skip match requires sorted merge, wide skip and match mask");
  if (plan->build_mask_vec &&
      (!plan->sorted_merge || !plan->build_mask || !plan->build_mask_fast))
    return fail(err, errlen,
                "vector build mask requires sorted merge and build mask fast");
  if (plan->block_pass_buffer &&
      (!plan->fused_skip_match || !plan->build_mask || !plan->build_mask_fast))
    return fail(err, errlen,
                "block pass buffer requires fused skip match and build mask fast");
  if (plan->semi_filter_vec &&
      (!plan->semi_filter || !plan->sorted_merge || !plan->build_mask ||
       !plan->build_mask_fast || !plan->build_mask_vec))
    return fail(err, errlen,
                "vector semi filter requires sorted merge, semi filter and "
                "build mask fast/vector");
  if (plan->semi_filter) {
    if (!plan->sorted_merge)
      return fail(err, errlen, "semi filter requires sorted merge");
    layout->semi_key = column_of(build, plan->semi_key_column, err, errlen);
    if (layout->semi_key == NULL)
      return AIGEN_INVALID;
    if (layout->semi_key->type != AIGEN_TYPE_I32)
      return fail(err, errlen, "semi filter key must be an i32 build column");
  }
  if (plan->sorted_merge)
    return validate_sorted_merge(plan, build, probe, layout, err, errlen);
  return AIGEN_OK;
}

/* ------------------------------------------------------------- reference */

static double load_scalar(const aigen_dataset *dataset,
                          const aigen_column *column, uint64_t row) {
  const void *bytes = aigen_column_bytes(dataset, column);
  if (column->type == AIGEN_TYPE_F64)
    return ((const double *)bytes)[row];
  if (column->type == AIGEN_TYPE_I32)
    return (double)((const int32_t *)bytes)[row];
  return (double)((const int8_t *)bytes)[row];
}

static int gate_holds(int32_t carried, aigen_comparison op, int64_t gate) {
  switch (op) {
  case AIGEN_CMP_LE:
    return (int64_t)carried <= gate;
  case AIGEN_CMP_LT:
    return (int64_t)carried < gate;
  case AIGEN_CMP_GE:
    return (int64_t)carried >= gate;
  case AIGEN_CMP_GT:
    return (int64_t)carried > gate;
  case AIGEN_CMP_EQ:
    return (int64_t)carried == gate;
  }
  return 0;
}

static int predicate_holds(const aigen_dataset *dataset,
                           const aigen_column *column,
                           const aigen_column *rhs_column,
                           const aigen_predicate *predicate, uint64_t row) {
  const double left = load_scalar(dataset, column, row);
  const double right =
      rhs_column != NULL ? load_scalar(dataset, rhs_column, row)
                         : (column->type == AIGEN_TYPE_F64
                                ? predicate->value_f64
                                : (double)predicate->value_int);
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

static int semi_contains(const aigen_join_semi *semi, int32_t key) {
  int64_t offset;
  if (semi == NULL || semi->bits == NULL)
    return 0;
  offset = (int64_t)key - semi->key_min;
  if (offset < 0 || (uint64_t)offset >= semi->key_count)
    return 0;
  return (int)((semi->bits[(uint64_t)offset >> 6] >>
                ((uint64_t)offset & 63)) &
               1u);
}

static aigen_status resolve_semi_side(const aigen_dataset *inner,
                                      const char *key_column,
                                      const aigen_predicate *predicates,
                                      size_t predicate_count,
                                      const aigen_column **key_out,
                                      aigen_column *columns, char *err,
                                      size_t errlen) {
  size_t index;
  if (inner == NULL || key_column == NULL || key_out == NULL)
    return fail(err, errlen, "semi join requires an inner dataset and key");
  if (predicate_count > AIGEN_MAX_PREDICATES ||
      (predicate_count > 0 && predicates == NULL))
    return fail(err, errlen, "semi join declares too many predicates");
  *key_out = column_of(inner, key_column, err, errlen);
  if (*key_out == NULL)
    return AIGEN_INVALID;
  if ((*key_out)->type != AIGEN_TYPE_I32)
    return fail(err, errlen, "semi join inner key must be i32");
  for (index = 0; index < predicate_count; ++index) {
    const aigen_column *column;
    if (predicates[index].right_column != NULL)
      return fail(err, errlen,
                  "semi join predicates do not support column-to-column "
                  "comparisons");
    column = column_of(inner, predicates[index].column, err, errlen);
    if (column == NULL)
      return AIGEN_INVALID;
    if (column->type != AIGEN_TYPE_F64 &&
        (predicates[index].value_int < INT32_MIN ||
         predicates[index].value_int > INT32_MAX))
      return fail(err, errlen,
                  "semi join predicate threshold does not fit in i32");
    columns[index] = *column;
  }
  return AIGEN_OK;
}

#define SEMI_STORE_SEQ(KEEP)                                                   \
  do {                                                                         \
    scratch[row] = (uint8_t)(KEEP);                                            \
  } while (0)

#define SEMI_STORE_INDEX(KEEP)                                                 \
  do {                                                                         \
    const uint64_t offset_ =                                                   \
        (uint64_t)((int64_t)keys[row] - semi->key_min);                        \
    scratch[offset_] |= (uint8_t)(KEEP);                                       \
  } while (0)

#define SEMI_SCAN_INT(CTYPE, VALUES, STORE)                                    \
  do {                                                                         \
    const CTYPE *values_ = (VALUES);                                           \
    const int64_t bound_ = pred->value_int;                                    \
    switch (pred->op) {                                                        \
    case AIGEN_CMP_LE:                                                         \
      for (row = 0; row < inner->rows; ++row)                                  \
        STORE((int64_t)values_[row] <= bound_);                                \
      break;                                                                   \
    case AIGEN_CMP_LT:                                                         \
      for (row = 0; row < inner->rows; ++row)                                  \
        STORE((int64_t)values_[row] < bound_);                                 \
      break;                                                                   \
    case AIGEN_CMP_GE:                                                         \
      for (row = 0; row < inner->rows; ++row)                                  \
        STORE((int64_t)values_[row] >= bound_);                                \
      break;                                                                   \
    case AIGEN_CMP_GT:                                                         \
      for (row = 0; row < inner->rows; ++row)                                  \
        STORE((int64_t)values_[row] > bound_);                                 \
      break;                                                                   \
    default:                                                                   \
      for (row = 0; row < inner->rows; ++row)                                  \
        STORE((int64_t)values_[row] == bound_);                                \
      break;                                                                   \
    }                                                                          \
  } while (0)

#define SEMI_SCAN_F64(VALUES, STORE)                                           \
  do {                                                                         \
    const double *values_ = (VALUES);                                          \
    const double bound_ = pred->value_f64;                                     \
    switch (pred->op) {                                                        \
    case AIGEN_CMP_LE:                                                         \
      for (row = 0; row < inner->rows; ++row)                                  \
        STORE(values_[row] <= bound_);                                         \
      break;                                                                   \
    case AIGEN_CMP_LT:                                                         \
      for (row = 0; row < inner->rows; ++row)                                  \
        STORE(values_[row] < bound_);                                          \
      break;                                                                   \
    case AIGEN_CMP_GE:                                                         \
      for (row = 0; row < inner->rows; ++row)                                  \
        STORE(values_[row] >= bound_);                                         \
      break;                                                                   \
    case AIGEN_CMP_GT:                                                         \
      for (row = 0; row < inner->rows; ++row)                                  \
        STORE(values_[row] > bound_);                                          \
      break;                                                                   \
    default:                                                                   \
      for (row = 0; row < inner->rows; ++row)                                  \
        STORE(values_[row] == bound_);                                         \
      break;                                                                   \
    }                                                                          \
  } while (0)

/* Pack the 0/1 staging bytes (padded to 64 bytes per word) into the membership
 * bitset. The SWAR multiply gathers the eight byte flags of an 8-byte group
 * into one mask byte; it assumes little-endian byte order like the container. */
static void semi_pack_bits(const aigen_join_semi *semi) {
  const size_t words =
      semi->key_count == 0 ? 1u : (size_t)((semi->key_count + 63u) / 64u);
  const uint8_t *scratch = semi->scratch;
  size_t word;
  for (word = 0; word < words; ++word) {
    uint64_t mask = 0;
    int group;
    for (group = 0; group < 8; ++group) {
      uint64_t value;
      memcpy(&value, scratch + word * 64u + (size_t)group * 8u,
             sizeof value);
      mask |= ((value * UINT64_C(0x0102040810204080)) >> 56)
              << (unsigned)(group * 8);
    }
    semi->bits[word] = mask;
  }
}

/* Sequential inner keys and an i8 equality predicate can be packed word by
 * word straight from the value column: SWAR zero-byte detection produces the
 * high-bit mask for eight values, the multiply gathers those bits into one
 * byte, and the 64-row bit word is written directly without byte staging. */
static void semi_fill_seq_i8_eq_direct(aigen_join_semi *semi,
                                       const int8_t *values, uint64_t rows,
                                       int64_t bound) {
  const uint64_t words =
      semi->key_count == 0 ? 1u : (semi->key_count + 63u) / 64u;
  const uint64_t limit = rows < semi->key_count ? rows : semi->key_count;
#if defined(__SSE2__) && !defined(__FILC__)
  const __m128i want = _mm_set1_epi8((char)(int8_t)bound);
  size_t word;
  for (word = 0; word < words; ++word) {
    uint64_t mask = 0;
    int group;
    for (group = 0; group < 4; ++group) {
      const uint64_t base = (uint64_t)word * 64u + (uint64_t)group * 16u;
      __m128i value;
      if (base + 16u <= limit) {
        memcpy(&value, values + base, 16);
      } else {
        unsigned char tail[16] = {0};
        if (base < limit)
          memcpy(tail, values + base, (size_t)(limit - base));
        memcpy(&value, tail, 16);
      }
      {
        const __m128i eq = _mm_cmpeq_epi8(value, want);
        mask |= (uint64_t)(unsigned)_mm_movemask_epi8(eq)
                << (unsigned)(group * 16);
      }
    }
    if (word + 1u == words && (limit & 63u) != 0u)
      mask &= (UINT64_C(1) << (limit & 63u)) - 1u;
    semi->bits[word] = mask;
  }
#else
  const uint64_t splat =
      UINT64_C(0x0101010101010101) * (uint64_t)(uint8_t)(int8_t)bound;
  const uint64_t lo7 = UINT64_C(0x7F7F7F7F7F7F7F7F);
  const uint64_t hi = UINT64_C(0x8080808080808080);
  size_t word;
  for (word = 0; word < words; ++word) {
    uint64_t mask = 0;
    int group;
    for (group = 0; group < 8; ++group) {
      const uint64_t base = (uint64_t)word * 64u + (uint64_t)group * 8u;
      const uint64_t valid =
          base < limit ? (limit - base < 8u ? limit - base : 8u) : 0u;
      uint64_t value = 0;
      if (valid == 8u) {
        memcpy(&value, values + base, 8);
      } else if (valid > 0) {
        unsigned char tail[8] = {0};
        memcpy(tail, values + base, (size_t)valid);
        memcpy(&value, tail, 8);
      }
      {
        const uint64_t diff = value ^ splat;
        const uint64_t eq_hi =
            (~((((diff & lo7) + lo7)) | diff | lo7)) & hi;
        const uint64_t bits =
            (((eq_hi >> 7) * UINT64_C(0x0102040810204080)) >> 56) &
            UINT64_C(0xFF);
        mask |= bits << (unsigned)(group * 8);
      }
    }
    if (word + 1u == words && (limit & 63u) != 0u)
      mask &= (UINT64_C(1) << (limit & 63u)) - 1u;
    semi->bits[word] = mask;
  }
#endif
}

static void semi_fill_resolved(const aigen_dataset *inner,
                               const aigen_column *key,
                               const aigen_predicate *predicates,
                               const aigen_column *columns,
                               size_t predicate_count,
                               aigen_join_semi *semi) {
  const int32_t *keys = aigen_column_bytes(inner, key);
  const size_t words =
      semi->key_count == 0 ? 1u : (size_t)((semi->key_count + 63u) / 64u);
  uint64_t row;
  if (predicate_count == 1 && semi->scratch != NULL) {
    const aigen_predicate *pred = &predicates[0];
    const aigen_column *column = &columns[0];
    uint8_t *scratch = semi->scratch;
    if (semi->key_count == 0) {
      memset(semi->bits, 0, words * sizeof *semi->bits);
      return;
    }
    if (semi->sequential_keys && column->type == AIGEN_TYPE_I8 &&
        pred->op == AIGEN_CMP_EQ) {
      semi_fill_seq_i8_eq_direct(semi, aigen_column_bytes(inner, column),
                                 inner->rows, pred->value_int);
      return;
    }
    memset(scratch, 0, words * 64u * sizeof *scratch);
    if (column->type == AIGEN_TYPE_I8) {
      if (semi->sequential_keys)
        SEMI_SCAN_INT(int8_t, aigen_column_bytes(inner, column),
                      SEMI_STORE_SEQ);
      else
        SEMI_SCAN_INT(int8_t, aigen_column_bytes(inner, column),
                      SEMI_STORE_INDEX);
    } else if (column->type == AIGEN_TYPE_I32) {
      if (semi->sequential_keys)
        SEMI_SCAN_INT(int32_t, aigen_column_bytes(inner, column),
                      SEMI_STORE_SEQ);
      else
        SEMI_SCAN_INT(int32_t, aigen_column_bytes(inner, column),
                      SEMI_STORE_INDEX);
    } else {
      if (semi->sequential_keys)
        SEMI_SCAN_F64(aigen_column_bytes(inner, column), SEMI_STORE_SEQ);
      else
        SEMI_SCAN_F64(aigen_column_bytes(inner, column), SEMI_STORE_INDEX);
    }
    semi_pack_bits(semi);
    return;
  }
  memset(semi->bits, 0, words * sizeof *semi->bits);
  if (semi->key_count == 0)
    return;
  for (row = 0; row < inner->rows; ++row) {
    int keep = 1;
    size_t index;
    int64_t offset;
    for (index = 0; index < predicate_count; ++index)
      if (!predicate_holds(inner, &columns[index], NULL, &predicates[index],
                           row)) {
        keep = 0;
        break;
      }
    if (!keep)
      continue;
    offset = (int64_t)keys[row] - semi->key_min;
    if (offset < 0 || (uint64_t)offset >= semi->key_count)
      continue;
    semi->bits[(uint64_t)offset >> 6] |=
        UINT64_C(1) << ((uint64_t)offset & 63);
  }
}

#undef SEMI_SCAN_F64
#undef SEMI_SCAN_INT
#undef SEMI_STORE_INDEX
#undef SEMI_STORE_SEQ

aigen_status aigen_join_semi_prepare(const aigen_dataset *inner,
                                     const char *key_column,
                                     const aigen_predicate *predicates,
                                     size_t predicate_count,
                                     aigen_join_semi *semi, char *err,
                                     size_t errlen) {
  const aigen_column *key = NULL;
  aigen_column columns[AIGEN_MAX_PREDICATES];
  const int32_t *keys;
  int64_t minimum = INT32_MAX;
  int64_t maximum = INT32_MIN;
  int64_t all_min = INT64_MAX;
  int64_t all_max = INT64_MIN;
  int all_keys_ranged = 0;
  int sequential = 0;
  uint64_t words;
  uint64_t row;
  if (semi == NULL)
    return fail(err, errlen, "semi join output set is required");
  memset(semi, 0, sizeof *semi);
  if (resolve_semi_side(inner, key_column, predicates, predicate_count, &key,
                        columns, err, errlen) != AIGEN_OK)
    return AIGEN_INVALID;
  keys = aigen_column_bytes(inner, key);
  for (row = 0; row < inner->rows; ++row) {
    if ((int64_t)keys[row] < all_min)
      all_min = keys[row];
    if ((int64_t)keys[row] > all_max)
      all_max = keys[row];
  }
  if (inner->rows == 0) {
    semi->key_min = 0;
    semi->key_count = 0;
    all_keys_ranged = 1;
  } else if (all_max >= all_min) {
    const uint64_t range = (uint64_t)(all_max - all_min) + 1u;
    if (range <= AIGEN_JOIN_SEMI_MAX_KEYS) {
      semi->key_min = all_min;
      semi->key_count = range;
      all_keys_ranged = 1;
      if (range == inner->rows) {
        sequential = 1;
        for (row = 0; row < inner->rows; ++row)
          if ((int64_t)keys[row] != all_min + (int64_t)row) {
            sequential = 0;
            break;
          }
      }
    }
  }
  if (!all_keys_ranged) {
    for (row = 0; row < inner->rows; ++row) {
      int keep = 1;
      size_t index;
      for (index = 0; index < predicate_count; ++index)
        if (!predicate_holds(inner, &columns[index], NULL, &predicates[index],
                             row)) {
          keep = 0;
          break;
        }
      if (!keep)
        continue;
      if (keys[row] < minimum)
        minimum = keys[row];
      if (keys[row] > maximum)
        maximum = keys[row];
    }
    if (minimum <= maximum) {
      semi->key_min = minimum;
      semi->key_count = (uint64_t)(maximum - minimum) + 1u;
    } else {
      semi->key_min = 0;
      semi->key_count = 0;
    }
    if (semi->key_count > AIGEN_JOIN_SEMI_MAX_KEYS)
      return fail(err, errlen,
                  "semi join key range exceeds dense membership bound");
  }
  semi->sequential_keys = sequential;
  words = semi->key_count == 0 ? 1u : (semi->key_count + 63u) / 64u;
  semi->bits = calloc((size_t)words, sizeof *semi->bits);
  if (all_keys_ranged)
    semi->scratch = malloc((size_t)words * 64u);
  if (semi->bits == NULL || (all_keys_ranged && semi->scratch == NULL)) {
    free(semi->bits);
    free(semi->scratch);
    memset(semi, 0, sizeof *semi);
    return fail(err, errlen, "cannot allocate semi join membership set");
  }
  semi_fill_resolved(inner, key, predicates, columns, predicate_count, semi);
  return AIGEN_OK;
}

aigen_status aigen_join_semi_fill(const aigen_dataset *inner,
                                  const char *key_column,
                                  const aigen_predicate *predicates,
                                  size_t predicate_count,
                                  aigen_join_semi *semi, char *err,
                                  size_t errlen) {
  const aigen_column *key = NULL;
  aigen_column columns[AIGEN_MAX_PREDICATES];
  if (semi == NULL || semi->bits == NULL)
    return fail(err, errlen, "semi join set is not prepared");
  if (resolve_semi_side(inner, key_column, predicates, predicate_count, &key,
                        columns, err, errlen) != AIGEN_OK)
    return AIGEN_INVALID;
  semi_fill_resolved(inner, key, predicates, columns, predicate_count, semi);
  return AIGEN_OK;
}

void aigen_join_semi_release(aigen_join_semi *semi) {
  if (semi == NULL)
    return;
  free(semi->bits);
  free(semi->scratch);
  memset(semi, 0, sizeof *semi);
}

static double evaluate(const aigen_expr *expr, const aigen_join_layout *layout,
                       const aigen_dataset *probe, uint64_t row) {
  size_t index;
  if (expr->kind == AIGEN_EXPR_CONST)
    return expr->constant;
  if (expr->kind == AIGEN_EXPR_COLUMN) {
    for (index = 0; index < layout->probe_column_count; ++index)
      if (strcmp(layout->probe_columns[index]->name, expr->column) == 0)
        return ((const double *)aigen_column_bytes(
            probe, layout->probe_columns[index]))[row];
    return 0.0;
  }
  {
    const double left = evaluate(expr->left, layout, probe, row);
    const double right = evaluate(expr->right, layout, probe, row);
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

aigen_status aigen_join_reference_semi(const aigen_join_plan *plan,
                                       const aigen_dataset *build,
                                       const aigen_dataset *probe,
                                       const aigen_join_semi *semi,
                                       aigen_join_group *groups,
                                       aigen_join_stats *stats, char *err,
                                       size_t errlen) {
  aigen_join_layout layout;
  const uint32_t capacity = plan != NULL ? plan->table_capacity : 0;
  const uint32_t mask = capacity - 1;
  /* Multiply-shift: dense order keys map badly through `key & mask`, so the
   * reference and the kernel both mix the key first. */
  uint32_t log2_capacity = 0;
  while ((1u << log2_capacity) < capacity)
    log2_capacity += 1;
  const int32_t *build_keys;
  const int32_t *probe_keys;
  const int32_t *semi_keys = NULL;
  size_t slot;
  uint64_t row;

  if (groups == NULL || stats == NULL)
    return fail(err, errlen, "groups and stats are required");
  if (aigen_join_validate(plan, build, probe, &layout, err, errlen) != AIGEN_OK)
    return AIGEN_INVALID;
  if (plan->semi_filter) {
    if (semi == NULL || semi->bits == NULL)
      return fail(err, errlen,
                  "semi filter plan needs a prepared membership set");
    semi_keys = aigen_column_bytes(build, layout.semi_key);
  }
  memset(stats, 0, sizeof *stats);
  for (slot = 0; slot < capacity; ++slot) {
    groups[slot].key = 0;
    groups[slot].count = 0;
  }
  build_keys = aigen_column_bytes(build, layout.build_key);
  probe_keys = aigen_column_bytes(probe, layout.probe_key);

  const int bloom_on = plan->runtime_filter && plan->bloom_bits != 0;
  uint8_t *bloom = NULL;
  if (bloom_on) {
    bloom = calloc((size_t)plan->bloom_bits / 8, 1);
    if (bloom == NULL)
      return fail(err, errlen, "cannot allocate the runtime filter");
  }

  const uint32_t partition_mask = plan->partition_count > 1
                                      ? plan->partition_count - 1
                                      : 0;
  /* Build. */
  for (row = 0; plan->phases != AIGEN_JOIN_PHASE_PROBE && row < build->rows;
       ++row) {
    size_t predicate_index;
    uint32_t key;
    int keep = 1;
    for (predicate_index = 0; predicate_index < layout.build_predicate_count;
         ++predicate_index)
      if (!predicate_holds(build, layout.build_predicates[predicate_index],
                           layout.build_predicate_rhs[predicate_index],
                           &plan->build.predicates[predicate_index], row)) {
        keep = 0;
        break;
      }
    if (!keep)
      continue;
    if (plan->semi_filter && !semi_contains(semi, semi_keys[row]))
      continue;
    key = (uint32_t)build_keys[row];
    if (partition_mask != 0 && (key & partition_mask) !=
                                   (uint32_t)plan->partition_index)
      continue;
    {
      const uint32_t mixed = key * 2654435761u;
      slot = (mixed >> (32 - log2_capacity)) & mask;
    }
    stats->build_attempts += 1;
    /* Bounded probe: a table smaller than the key set has no empty slot, and an
     * unbounded loop turns a mis-sized experiment into a hang. Overflowing means
     * "treat as full", which the caller sees as a missing group. */
    {
      uint32_t steps = 0;
      while (groups[slot].key != 0 && (uint32_t)groups[slot].key != key) {
        slot = (slot + 1) & mask;
        stats->build_steps += 1;
        if (++steps > mask)
          break;
      }
      if (steps > mask)
        continue;
    }
    if (groups[slot].key == 0) {
      size_t carried_index;
      if (bloom_on) {
        const uint32_t bits = plan->bloom_bits;
        const uint32_t h1 = (key * 2654435761u) & (bits - 1);
        const uint32_t h2 = ((key * 2246822519u) >> 7) & (bits - 1);
        if (plan->bitmap_filter) {
          const int64_t offset = (int64_t)(int32_t)key - layout.build_key_min;
          if (offset >= 0 && offset < (int64_t)bits)
            ((uint64_t *)bloom)[(uint64_t)offset >> 6] |=
                UINT64_C(1) << ((uint64_t)offset & 63);
        } else if (plan->blocked_bloom) {
          const uint32_t word = (h1 >> 6) & (bits / 64u - 1u);
          const uint64_t mask = (UINT64_C(1) << (h1 & 63)) |
                                (UINT64_C(1) << (h2 & 63));
          ((uint64_t *)bloom)[word] |= mask;
        } else {
          bloom[h1 >> 3] |= (uint8_t)(1u << (h1 & 7));
          bloom[h2 >> 3] |= (uint8_t)(1u << (h2 & 7));
        }
      }
      groups[slot].key = (int32_t)key;
      groups[slot].count = 0;
      for (carried_index = 0; carried_index < AIGEN_JOIN_MAX_CARRIED;
           ++carried_index)
        groups[slot].carried[carried_index] = 0;
      for (carried_index = 0; carried_index < layout.carried_count;
           ++carried_index)
        groups[slot].carried[carried_index] =
            ((const int32_t *)aigen_column_bytes(
                build, layout.carried[carried_index]))[row];
    }
  }

  /* Probe. */
  for (row = 0; plan->phases != AIGEN_JOIN_PHASE_BUILD && row < probe->rows;
       ++row) {
    size_t predicate_index;
    size_t aggregate_index;
    uint32_t key;
    int keep = 1;
    for (predicate_index = 0; predicate_index < layout.probe_predicate_count;
         ++predicate_index)
      if (!predicate_holds(probe, layout.probe_predicates[predicate_index],
                           layout.probe_predicate_rhs[predicate_index],
                           &plan->probe.predicates[predicate_index], row)) {
        keep = 0;
        break;
      }
    if (!keep)
      continue;
    key = (uint32_t)probe_keys[row];
    if (partition_mask != 0 && (key & partition_mask) !=
                                   (uint32_t)plan->partition_index)
      continue;
    if (bloom_on) {
      const uint32_t bits = plan->bloom_bits;
      const uint32_t h1 = (key * 2654435761u) & (bits - 1);
      const uint32_t h2 = ((key * 2246822519u) >> 7) & (bits - 1);
      int hit;
      if (plan->bitmap_filter) {
        const int64_t offset = (int64_t)(int32_t)key - layout.build_key_min;
        hit = offset >= 0 && offset < (int64_t)bits &&
              ((((uint64_t *)bloom)[(uint64_t)offset >> 6] >>
                ((uint64_t)offset & 63)) &
               1u);
      } else if (plan->blocked_bloom) {
        const uint32_t word = (h1 >> 6) & (bits / 64u - 1u);
        const uint64_t value = ((uint64_t *)bloom)[word];
        const uint64_t mask = (UINT64_C(1) << (h1 & 63)) |
                              (UINT64_C(1) << (h2 & 63));
        hit = (value & mask) == mask;
      } else {
        hit = ((bloom[h1 >> 3] >> (h1 & 7)) & 1u) &&
              ((bloom[h2 >> 3] >> (h2 & 7)) & 1u);
      }
      if (!hit) {
        stats->runtime_filtered += 1;
        continue;
      }
    }
    {
      const uint32_t mixed = key * 2654435761u;
      slot = (mixed >> (32 - log2_capacity)) & mask;
    }
    stats->probe_attempts += 1;
    {
      uint32_t steps = 0;
      while (groups[slot].key != 0 && (uint32_t)groups[slot].key != key) {
        slot = (slot + 1) & mask;
        stats->probe_steps += 1;
        if (++steps > mask)
          break;
      }
      if (steps > mask)
        continue;
    }
    if (groups[slot].key == 0)
      continue; /* inner join: no build row, no output row */
    groups[slot].count += 1;
    stats->joined_rows += 1;
    for (aggregate_index = 0; aggregate_index < plan->aggregate_count;
         ++aggregate_index) {
      const aigen_aggregate *aggregate = &plan->aggregates[aggregate_index];
      if (aggregate->kind == AIGEN_AGG_COUNT)
        continue;
      int gate = layout.aggregate_gate_carried[aggregate_index];
      if (gate >= 0 &&
          !gate_holds(groups[slot].carried[gate], aggregate->gate_op,
                      aggregate->gate_value))
        continue;
      groups[slot].sums[aggregate_index] +=
          evaluate(aggregate->value, &layout, probe, row);
    }
  }
  for (slot = 0; slot < capacity; ++slot)
    if (groups[slot].key != 0)
      stats->groups += 1;
  free(bloom);
  return AIGEN_OK;
}

aigen_status aigen_join_reference(const aigen_join_plan *plan,
                                  const aigen_dataset *build,
                                  const aigen_dataset *probe,
                                  aigen_join_group *groups,
                                  aigen_join_stats *stats, char *err,
                                  size_t errlen) {
  return aigen_join_reference_semi(plan, build, probe, NULL, groups, stats,
                                   err, errlen);
}

static int compare_groups(const void *left, const void *right) {
  const aigen_join_group *a = left;
  const aigen_join_group *b = right;
  if (a->sums[0] > b->sums[0])
    return -1;
  if (a->sums[0] < b->sums[0])
    return 1;
  if (a->key < b->key)
    return -1;
  if (a->key > b->key)
    return 1;
  return 0;
}

uint64_t aigen_join_top_digest(aigen_join_group *groups, size_t capacity,
                               size_t top, char *out, size_t outlen) {
  uint64_t hash = 0xcbf29ce484222325ull;
  aigen_join_group *dense;
  size_t count = 0;
  size_t index;
  size_t emitted;

  if (out != NULL && outlen > 0)
    out[0] = '\0';
  if (groups == NULL || capacity == 0)
    return hash;
  dense = malloc(capacity * sizeof *dense);
  if (dense == NULL)
    return hash;
  for (index = 0; index < capacity; ++index)
    if (groups[index].key != 0)
      dense[count++] = groups[index];
  /* Sorting once is O(n log n); a k-pass selection over a million groups is
   * O(k n) scans, which is slower than the query it is describing. */
  qsort(dense, count, sizeof *dense, compare_groups);
  emitted = count < top ? count : top;
  for (index = 0; index < emitted; ++index) {
    const unsigned char *bytes = (const unsigned char *)&dense[index];
    size_t byte;
    for (byte = 0; byte < sizeof(aigen_join_group); ++byte) {
      hash ^= bytes[byte];
      hash *= 0x100000001b3ull;
    }
    if (out != NULL && outlen > 0) {
      const size_t used = strlen(out);
      if (used + 32 < outlen)
        snprintf(out + used, outlen - used, "%d:%.6f ", dense[index].key,
                 dense[index].sums[0]);
    }
  }
  free(dense);
  return hash;
}
