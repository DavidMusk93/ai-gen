#include "aigen_rel_flow_bridge.h"
#include "aigen_flow_lane.h"
#include "aigen_rel_exec.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define BRIDGE_NUMERIC_SLOTS 5u
#define BRIDGE_PRESENT_SUM UINT32_MAX

static const uint32_t bridge_numeric_slots[BRIDGE_NUMERIC_SLOTS] = {0, 3, 2, 4, 1};
_Alignas(64) static const unsigned char bridge_zero_column[64];

typedef struct {
  const char *ptr[3];
  uint32_t len[3];
  aigen_raw_slice rep[3];
  int16_t single[256];
  uint32_t count;
} bridge_string_map;

struct lane_flow_group_bridge {
  uint32_t node_index;
  uint32_t group_count;
  uint32_t group_col[2];
  uint32_t group_slot[2];
  uint32_t group_domain[2];
  uint32_t numeric_count;
  uint32_t numeric_col[BRIDGE_NUMERIC_SLOTS];
  uint32_t numeric_slot[BRIDGE_NUMERIC_SLOTS];
  aigen_rel_type numeric_type[BRIDGE_NUMERIC_SLOTS];
  uint32_t aggregate_count;
  uint32_t present_sum;
  aigen_flow_plan flow_plan;
  aigen_flow_layout layout;
  aigen_flow_fn aggregate;
  aigen_flow_fn finalize;
  uint64_t attempts;
  uint64_t used;
  uint64_t fallbacks;
  uint64_t encoded_rows;
  bridge_string_map stream_maps[2];
  const char *stream_base[2];
  uint64_t stream_rows;
  int stream_active;
  _Alignas(64) unsigned char stream_scratch[11u * AIGEN_FLOW_BATCH + 64u];
};

typedef struct {
  const aigen_rel_plan *plan;
  struct lane_flow_group_bridge *bridge;
  int32_t expr_node[AIGEN_REL_MAX_EXPRS];
  int32_t column_node[AIGEN_FLOW_COLUMNS];
  uint64_t const_value[8];
  int32_t const_node[8];
  uint32_t const_count;
} bridge_builder;

static int bridge_fallback(struct lane_flow_group_bridge *bridge) {
  bridge->fallbacks++;
  return 0;
}

static int bridge_stream_fail(struct lane_flow_group_bridge *bridge) {
  bridge->fallbacks++;
  bridge->stream_active = 0;
  return 0;
}

/* Only 64-bit integer atoms are bridged. Loading a signed i64 as u64 and
 * applying add/sub/mul modulo 2^64 preserves the full-chain i64 low bits, so
 * per-tile range scans are unnecessary; narrow i32/date columns are excluded
 * because zero extension would differ from sign extension. */
static int bridge_numeric_type(aigen_rel_type type) {
  return type == AIGEN_REL_TYPE_I64 || type == AIGEN_REL_TYPE_DEC2 ||
         type == AIGEN_REL_TYPE_DEC4 || type == AIGEN_REL_TYPE_DEC6;
}

static int bridge_node_consumes(const aigen_rel_node *node, uint32_t index) {
  switch (node->kind) {
  case AIGEN_REL_NODE_FILTER:
    return node->u.filter.input == index;
  case AIGEN_REL_NODE_PROJECT:
    return node->u.project.input == index;
  case AIGEN_REL_NODE_GROUP:
    return node->u.group.input == index;
  case AIGEN_REL_NODE_TOPN:
    return node->u.topn.input == index;
  case AIGEN_REL_NODE_JOIN:
    return node->u.join.left == index || node->u.join.right == index;
  default:
    return 0;
  }
}

/* The flow kernel emits groups in radix-code order. The bridge is admitted
 * only when every consumer path reaches a TOPN, so output row order cannot
 * change the exact result digest of unsorted group results. */
static int bridge_sorted_consumer(const aigen_rel_plan *plan, uint32_t index,
                                  uint32_t depth) {
  if (depth > plan->node_count)
    return 0;
  int found = 0;
  for (uint32_t node_index = 0; node_index < plan->node_count; ++node_index) {
    const aigen_rel_node *node = &plan->node[node_index];
    if (!bridge_node_consumes(node, index))
      continue;
    found = 1;
    if (node->kind == AIGEN_REL_NODE_TOPN)
      continue;
    if (node->kind == AIGEN_REL_NODE_PROJECT &&
        bridge_sorted_consumer(plan, node_index, depth + 1))
      continue;
    return 0;
  }
  return found;
}

static int bridge_assign_column(struct lane_flow_group_bridge *bridge,
                                uint32_t column, aigen_rel_type type) {
  if (!bridge_numeric_type(type))
    return 0;
  for (uint32_t index = 0; index < bridge->numeric_count; ++index)
    if (bridge->numeric_col[index] == column)
      return bridge->numeric_type[index] == type;
  if (bridge->numeric_count >= BRIDGE_NUMERIC_SLOTS)
    return 0;
  uint32_t slot = bridge_numeric_slots[bridge->numeric_count];
  bridge->numeric_col[bridge->numeric_count] = column;
  bridge->numeric_slot[bridge->numeric_count] = slot;
  bridge->numeric_type[bridge->numeric_count] = type;
  bridge->numeric_count++;
  return 1;
}

static int bridge_collect_expression(const aigen_rel_plan *plan,
                                     const aigen_rel_node *input,
                                     struct lane_flow_group_bridge *bridge,
                                     uint32_t expr_index, uint32_t depth) {
  if (expr_index >= plan->expr_count || depth > 64)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[expr_index];
  switch (expr->kind) {
  case AIGEN_REL_EXPR_COLUMN:
    if (expr->column >= input->out_count)
      return 0;
    return bridge_assign_column(bridge, expr->column,
                                input->out_types[expr->column]);
  case AIGEN_REL_EXPR_CONST_I64:
    return expr->value >= 0;
  case AIGEN_REL_EXPR_ADD:
  case AIGEN_REL_EXPR_SUB:
  case AIGEN_REL_EXPR_MUL:
    return bridge_collect_expression(plan, input, bridge, expr->left,
                                     depth + 1) &&
           bridge_collect_expression(plan, input, bridge, expr->right,
                                     depth + 1);
  default:
    return 0;
  }
}

static int32_t bridge_new_node(bridge_builder *builder,
                               aigen_flow_node node) {
  aigen_flow_plan *plan = &builder->bridge->flow_plan;
  if (plan->nodes >= AIGEN_FLOW_NODES)
    return -1;
  uint32_t index = plan->nodes++;
  plan->node[index] = node;
  return (int32_t)index;
}

static int32_t bridge_const_node(bridge_builder *builder, uint64_t value) {
  for (uint32_t index = 0; index < builder->const_count; ++index)
    if (builder->const_value[index] == value)
      return builder->const_node[index];
  if (builder->const_count >= 8)
    return -1;
  int32_t node = bridge_new_node(builder,
                                 (aigen_flow_node){FLOW_CONST, 0, 0, value});
  if (node < 0)
    return -1;
  builder->const_value[builder->const_count] = value;
  builder->const_node[builder->const_count] = node;
  builder->const_count++;
  return node;
}

static int32_t bridge_column_node(bridge_builder *builder, uint32_t column) {
  for (uint32_t index = 0; index < builder->bridge->numeric_count; ++index) {
    if (builder->bridge->numeric_col[index] != column)
      continue;
    uint32_t slot = builder->bridge->numeric_slot[index];
    if (builder->column_node[slot] >= 0)
      return builder->column_node[slot];
    int32_t node = bridge_new_node(
        builder, (aigen_flow_node){FLOW_COLUMN, slot, 0, 0});
    if (node < 0)
      return -1;
    builder->column_node[slot] = node;
    return node;
  }
  return -1;
}

static int32_t bridge_expression_node(bridge_builder *builder,
                                      uint32_t expr_index) {
  if (expr_index >= builder->plan->expr_count)
    return -1;
  if (builder->expr_node[expr_index] >= 0)
    return builder->expr_node[expr_index];
  const aigen_rel_expr *expr = &builder->plan->expr[expr_index];
  int32_t node = -1;
  switch (expr->kind) {
  case AIGEN_REL_EXPR_COLUMN:
    node = bridge_column_node(builder, expr->column);
    break;
  case AIGEN_REL_EXPR_CONST_I64:
    node = bridge_const_node(builder, (uint64_t)expr->value);
    break;
  case AIGEN_REL_EXPR_ADD:
  case AIGEN_REL_EXPR_SUB:
  case AIGEN_REL_EXPR_MUL: {
    int32_t left = bridge_expression_node(builder, expr->left);
    int32_t right = bridge_expression_node(builder, expr->right);
    if (left < 0 || right < 0)
      return -1;
    aigen_flow_op op = expr->kind == AIGEN_REL_EXPR_ADD
                           ? FLOW_ADD
                           : (expr->kind == AIGEN_REL_EXPR_SUB ? FLOW_SUB
                                                               : FLOW_MUL);
    node = bridge_new_node(
        builder,
        (aigen_flow_node){op, (unsigned)left, (unsigned)right, 0});
    break;
  }
  default:
    return -1;
  }
  if (node < 0)
    return -1;
  builder->expr_node[expr_index] = node;
  return node;
}

static int bridge_prepare_flow_plan(struct lane_flow_group_bridge *bridge,
                                    const aigen_rel_plan *plan,
                                    const aigen_rel_node *node) {
  aigen_flow_plan *flow = &bridge->flow_plan;
  memset(flow, 0, sizeof(*flow));
  bridge_builder builder;
  memset(&builder, 0, sizeof(builder));
  builder.plan = plan;
  builder.bridge = bridge;
  for (uint32_t index = 0; index < AIGEN_REL_MAX_EXPRS; ++index)
    builder.expr_node[index] = -1;
  for (uint32_t index = 0; index < AIGEN_FLOW_COLUMNS; ++index)
    builder.column_node[index] = -1;

  int has_count = 0;
  uint32_t present_sum = BRIDGE_PRESENT_SUM;
  for (uint32_t a = 0; a < bridge->aggregate_count; ++a) {
    if (node->u.group.aggregate[a].kind == AIGEN_REL_AGG_COUNT) {
      int32_t count_node = bridge_const_node(&builder, 1);
      if (count_node < 0)
        return 0;
      if (!has_count)
        present_sum = a;
      has_count = 1;
      flow->sum[a] = (unsigned)count_node;
      flow->sums = a + 1;
      continue;
    }
    int32_t expression =
        bridge_expression_node(&builder, node->u.group.aggregate[a].expr);
    if (expression < 0)
      return 0;
    flow->sum[a] = (unsigned)expression;
    flow->sums = a + 1;
  }
  if (!has_count) {
    if (bridge->aggregate_count >= AIGEN_FLOW_SUMS)
      return 0;
    int32_t count_node = bridge_const_node(&builder, 1);
    if (count_node < 0)
      return 0;
    present_sum = bridge->aggregate_count;
    flow->sum[present_sum] = (unsigned)count_node;
    flow->sums = bridge->aggregate_count + 1;
  }
  bridge->present_sum = present_sum;
  flow->group_columns = bridge->group_count;
  flow->groups = 1;
  for (uint32_t k = 0; k < bridge->group_count; ++k) {
    flow->group_column[k] = bridge->group_slot[k];
    flow->group_domain[k] = bridge->group_domain[k];
    flow->groups *= bridge->group_domain[k];
  }
  return flow->nodes > 0 && flow->sums > 0 && flow->sums <= AIGEN_FLOW_SUMS &&
         flow->groups <= AIGEN_FLOW_GROUPS;
}

static int bridge_prepare_dummy(const struct lane_flow_group_bridge *bridge,
                                aigen_flow_data *dummy, char *error,
                                size_t capacity) {
  memset(dummy, 0, sizeof(*dummy));
  uint8_t group_dummy[2][8] = {{0}, {0}};
  for (unsigned column = 0; column < AIGEN_FLOW_COLUMNS; ++column) {
    dummy->column[column] = bridge_zero_column;
    dummy->range[column] = (aigen_flow_range){0, 0};
  }
  dummy->rows = bridge->flow_plan.groups;
  for (uint32_t k = 0; k < bridge->group_count; ++k) {
    dummy->column[bridge->group_slot[k]] = group_dummy[k];
    dummy->range[bridge->group_slot[k]] =
        (aigen_flow_range){0, bridge->group_domain[k] - 1u};
  }
  for (uint64_t group = 0; group < dummy->rows; ++group) {
    if (bridge->group_count == 1) {
      group_dummy[0][group] = (uint8_t)group;
    } else {
      uint32_t domain = bridge->group_domain[1];
      group_dummy[0][group] = (uint8_t)(group / domain);
      group_dummy[1][group] = (uint8_t)(group % domain);
    }
  }
  for (uint32_t index = 0; index < bridge->numeric_count; ++index) {
    uint32_t slot = bridge->numeric_slot[index];
    dummy->range[slot] =
        (aigen_flow_range){0, bridge->layout.domain_max[slot]};
  }
  return aigen_flow_admit_layout(&bridge->flow_plan, dummy, &bridge->layout,
                                 error, capacity);
}

int aigen_rel_flow_group_prepare(
    const aigen_rel_plan *plan, uint32_t node_index, jitkit_engine *engine,
    struct lane_flow_group_bridge **out, char *error, size_t capacity) {
  (void)error;
  (void)capacity;
  if (out)
    *out = NULL;
  if (!plan || !engine || !out || node_index >= plan->node_count)
    return 0;
  const aigen_rel_node *node = &plan->node[node_index];
  if (node->kind != AIGEN_REL_NODE_GROUP)
    return 0;
  uint32_t input_index = node->u.group.input;
  if (input_index >= plan->node_count)
    return 0;
  const aigen_rel_node *input = &plan->node[input_index];
  if (!bridge_sorted_consumer(plan, node_index, 0))
    return 0;
  uint32_t group_count = node->u.group.group_count;
  if (group_count < 1 || group_count > 2 ||
      group_count >= node->out_count)
    return 0;
  uint32_t aggregate_count = node->u.group.aggregate_count;
  if (aggregate_count < 1 || aggregate_count > AIGEN_REL_MAX_AGGS ||
      group_count + aggregate_count > node->out_count)
    return 0;
  struct lane_flow_group_bridge *bridge = calloc(1, sizeof(*bridge));
  if (!bridge)
    return 0;
  bridge->node_index = node_index;
  bridge->group_count = group_count;
  bridge->aggregate_count = aggregate_count;
  bridge->present_sum = BRIDGE_PRESENT_SUM;
  for (uint32_t k = 0; k < group_count; ++k) {
    uint32_t expr_index = node->u.group.group_key[k];
    if (expr_index >= plan->expr_count)
      goto reject;
    const aigen_rel_expr *expr = &plan->expr[expr_index];
    if (expr->kind != AIGEN_REL_EXPR_COLUMN ||
        expr->column >= input->out_count ||
        input->out_types[expr->column] != AIGEN_REL_TYPE_STR ||
        node->out_types[k] != AIGEN_REL_TYPE_STR)
      goto reject;
    if (k && expr->column == bridge->group_col[0])
      goto reject;
    bridge->group_col[k] = expr->column;
    bridge->group_slot[k] = k == 0 ? 5u : 6u;
    bridge->group_domain[k] = k == 0 ? 3u : 2u;
  }
  for (unsigned column = 0; column < AIGEN_FLOW_COLUMNS; ++column) {
    bridge->layout.width[column] = (unsigned char)aigen_flow_width[column];
    bridge->layout.domain_max[column] = aigen_flow_domain_max[column];
  }
  for (uint32_t a = 0; a < aggregate_count; ++a) {
    uint32_t output = group_count + a;
    if (!bridge_numeric_type(node->out_types[output]))
      goto reject;
    aigen_rel_agg_kind kind = node->u.group.aggregate[a].kind;
    if (kind == AIGEN_REL_AGG_COUNT)
      continue;
    if (kind != AIGEN_REL_AGG_SUM ||
        node->u.group.aggregate[a].expr >= plan->expr_count ||
        !bridge_collect_expression(plan, input, bridge,
                                   node->u.group.aggregate[a].expr, 0))
      goto reject;
  }
  if (!bridge_prepare_flow_plan(bridge, plan, node))
    goto reject;
  /* Numeric slots keep their canonical compile-time domain bounds so the
   * dummy flow admission passes, but load the full-chain column width directly.
   * FLOW_PACKED scalar aggregation does not consume range-based narrowing. */
  for (uint32_t index = 0; index < bridge->numeric_count; ++index) {
    uint32_t slot = bridge->numeric_slot[index];
    bridge->layout.width[slot] =
        (unsigned char)aigen_rel_type_width(bridge->numeric_type[index]);
  }
  aigen_flow_data dummy;
  char scratch[256] = {0};
  if (!bridge_prepare_dummy(bridge, &dummy, scratch, sizeof scratch))
    goto reject;
  if (!aigen_flow_prepare_shared_layout(
          engine, &bridge->flow_plan, &dummy, &bridge->layout, FLOW_PACKED,
          &bridge->aggregate, &bridge->finalize, scratch, sizeof scratch))
    goto reject;
  *out = bridge;
  return 1;
reject:
  free(bridge);
  return 0;
}

static void bridge_map_reset(bridge_string_map *map) {
  memset(map, 0, sizeof(*map));
  for (uint32_t index = 0; index < 256; ++index)
    map->single[index] = -1;
}

static int bridge_encode_group_column(const aigen_raw_slice *slices,
                                      const char *base,
                                      const uint64_t *selection, uint64_t rows,
                                      uint32_t domain, uint8_t *dest,
                                      bridge_string_map *map, int reset,
                                      uint64_t *max_code) {
  if (!slices || !base)
    return 0;
  if (reset)
    bridge_map_reset(map);
  uint64_t maximum = 0;
  for (uint64_t row = 0; row < rows; ++row) {
    uint64_t physical = selection ? selection[row] : row;
    aigen_raw_slice slice = slices[physical];
    uint64_t packed = 0;
    memcpy(&packed, &slice, sizeof(packed));
    const char *text = base + (packed & AIGEN_RAW_SLICE_MAX_OFFSET);
    int code = -1;
    if ((uint32_t)(packed >> 40) == 1u) {
      unsigned char character = (unsigned char)text[0];
      if (map->single[character] >= 0) {
        code = map->single[character];
      } else if (map->count < domain) {
        code = (int)map->count++;
        map->single[character] = (int16_t)code;
        map->ptr[code] = text;
        map->len[code] = 1;
        map->rep[code] = slice;
      } else {
        return 0;
      }
    } else {
      for (uint32_t candidate = 0; candidate < map->count; ++candidate) {
        if (map->len[candidate] != slice.length)
          continue;
        if (slice.length == 0 ||
            memcmp(map->ptr[candidate], text, slice.length) == 0) {
          code = (int)candidate;
          break;
        }
      }
      if (code < 0) {
        if (map->count >= domain)
          return 0;
        code = (int)map->count++;
        map->ptr[code] = text;
        map->len[code] = slice.length;
        map->rep[code] = slice;
      }
    }
    dest[row] = (uint8_t)code;
    if ((uint64_t)code > maximum)
      maximum = (uint64_t)code;
  }
  *max_code = maximum;
  return 1;
}

static const uint64_t *bridge_effective_selection(const uint64_t *selection,
                                                  uint64_t rows) {
  if (!selection)
    return NULL;
  for (uint64_t row = 0; row < rows; ++row)
    if (selection[row] != row)
      return selection;
  return NULL;
}



static int bridge_materialize(struct lane_flow_group_bridge *bridge,
                              const aigen_rel_node *node,
                              const bridge_string_map *maps,
                              const char *const *bases,
                              const aigen_flow_result *result,
                              aigen_rel_table *output, char *error,
                              size_t capacity) {
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             bridge->flow_plan.groups, bases, error,
                             capacity))
    return -1;
  uint64_t out_row = 0;
  for (uint32_t group = 0; group < bridge->flow_plan.groups; ++group) {
    if (!result->sum[group][bridge->present_sum])
      continue;
    for (uint32_t k = 0; k < bridge->group_count; ++k) {
      uint32_t code =
          bridge->group_count == 2
              ? (k == 0 ? group / bridge->group_domain[1]
                        : group % bridge->group_domain[1])
              : group;
      ((aigen_raw_slice *)output->data[k])[out_row] = maps[k].rep[code];
    }
    for (uint32_t a = 0; a < bridge->aggregate_count; ++a) {
      uint32_t column = bridge->group_count + a;
      ((int64_t *)output->data[column])[out_row] =
          (int64_t)result->sum[group][a];
    }
    out_row++;
  }
  output->rows = out_row;
  return 1;
}

int aigen_rel_flow_group_run(struct lane_flow_group_bridge *bridge,
                             const aigen_rel_plan *plan, uint32_t node_index,
                             const aigen_rel_table *input,
                             aigen_rel_table *output, char *error,
                             size_t capacity) {
  if (!bridge || !plan || node_index != bridge->node_index)
    return 0;
  if (!input || !output || input->rows == 0)
    return 0;
  const aigen_rel_node *node = &plan->node[node_index];
  uint64_t rows = input->rows;
  if (rows > (SIZE_MAX - 64u) / 11u)
    return bridge_fallback(bridge);
  bridge->attempts++;
  size_t total = (size_t)rows * 11u + 64u;
  int mapped = 0;
  unsigned char *block = aigen_rel_buffer_alloc(total, &mapped);
  if (!block)
    return bridge_fallback(bridge);
  unsigned char *aligned =
      (unsigned char *)(((uintptr_t)block + 63u) & ~(uintptr_t)63u);
  size_t offsets[AIGEN_FLOW_COLUMNS];
  size_t offset = 0;
  for (unsigned column = 0; column < AIGEN_FLOW_COLUMNS; ++column) {
    size_t width = aigen_flow_width[column];
    offset = (offset + width - 1u) / width * width;
    offsets[column] = offset;
    offset += width * (size_t)rows;
  }
  aigen_flow_data data;
  memset(&data, 0, sizeof(data));
  data.rows = rows;
  for (unsigned column = 0; column < AIGEN_FLOW_COLUMNS; ++column) {
    data.column[column] = aligned + offsets[column];
    data.range[column] = (aigen_flow_range){0, 0};
  }
  const uint64_t *selection =
      bridge_effective_selection(input->selection, rows);
  bridge_string_map maps[2];
  memset(maps, 0, sizeof(maps));
  int ok = selection == NULL;
  for (uint32_t k = 0; k < bridge->group_count && ok; ++k) {
    uint32_t column = bridge->group_col[k];
    if (column >= input->column_count || !input->data[column]) {
      ok = 0;
      break;
    }
    uint32_t slot = bridge->group_slot[k];
    uint64_t maximum = 0;
    if (!bridge_encode_group_column(
            (const aigen_raw_slice *)input->data[column],
            input->base[column], selection, rows,
            bridge->group_domain[k], (uint8_t *)data.column[slot], &maps[k], 1,
            &maximum)) {
      ok = 0;
      break;
    }
    data.range[slot] = (aigen_flow_range){0, maximum};
  }
  for (uint32_t index = 0; index < bridge->numeric_count && ok; ++index) {
    uint32_t column = bridge->numeric_col[index];
    if (column >= input->column_count || !input->data[column]) {
      ok = 0;
      break;
    }
    uint32_t slot = bridge->numeric_slot[index];
    data.column[slot] = input->data[column];
  }
  if (!ok) {
    aigen_rel_buffer_free(block, total, mapped);
    return bridge_fallback(bridge);
  }
  aigen_flow_result result = aigen_flow_run_layout(
      &data, &bridge->layout, bridge->aggregate, bridge->finalize);
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  for (uint32_t k = 0; k < bridge->group_count; ++k)
    bases[k] = input->base[bridge->group_col[k]];
  if (bridge_materialize(bridge, node, maps, bases, &result, output, error,
                         capacity) < 0) {
    aigen_rel_buffer_free(block, total, mapped);
    return bridge_fallback(bridge);
  }
  aigen_rel_buffer_free(block, total, mapped);
  bridge->used++;
  bridge->encoded_rows += rows;
  return 1;
}

int aigen_rel_flow_group_stream_init(struct lane_flow_group_bridge *bridge,
                                     uint32_t node_index) {
  if (!bridge || bridge->node_index != node_index)
    return 0;
  bridge->attempts++;
  bridge->stream_rows = 0;
  bridge->stream_active = 1;
  for (uint32_t k = 0; k < bridge->group_count; ++k) {
    bridge_map_reset(&bridge->stream_maps[k]);
    bridge->stream_base[k] = NULL;
  }
  return 1;
}

int aigen_rel_flow_group_stream_apply(
    struct lane_flow_group_bridge *bridge, const aigen_rel_plan *plan,
    uint32_t node_index, const aigen_rel_type *input_types,
    const void *const *data_columns, const char *const *bases,
    const uint64_t *selection_in, uint64_t rows, aigen_flow_io *io, char *error,
    size_t capacity) {
  (void)plan;
  (void)error;
  (void)capacity;
  if (!bridge || !bridge->stream_active ||
      node_index != bridge->node_index)
    return 0;
  if (rows == 0)
    return 1;
  if (!input_types || !data_columns || !bases || !io ||
      rows > AIGEN_FLOW_BATCH)
    return bridge_stream_fail(bridge);
  unsigned char *aligned =
      (unsigned char *)(((uintptr_t)bridge->stream_scratch + 63u) &
                        ~(uintptr_t)63u);
  size_t offsets[AIGEN_FLOW_COLUMNS];
  size_t offset = 0;
  for (unsigned column = 0; column < AIGEN_FLOW_COLUMNS; ++column) {
    size_t width = aigen_flow_width[column];
    offset = (offset + width - 1u) / width * width;
    offsets[column] = offset;
    offset += width * (size_t)rows;
  }
  aigen_flow_data data;
  memset(&data, 0, sizeof(data));
  for (unsigned column = 0; column < AIGEN_FLOW_COLUMNS; ++column) {
    data.column[column] = aligned + offsets[column];
    data.range[column] = (aigen_flow_range){0, 0};
  }
  const uint64_t *selection = bridge_effective_selection(selection_in, rows);
  int ok = selection == NULL;
  for (uint32_t k = 0; k < bridge->group_count && ok; ++k) {
    uint32_t column = bridge->group_col[k];
    if (column >= AIGEN_REL_MAX_COLUMNS || !data_columns[column] ||
        input_types[column] != AIGEN_REL_TYPE_STR || !bases[column]) {
      ok = 0;
      break;
    }
    if (bridge->stream_base[k] && bridge->stream_base[k] != bases[column]) {
      ok = 0;
      break;
    }
    bridge->stream_base[k] = bases[column];
    uint32_t slot = bridge->group_slot[k];
    uint64_t maximum = 0;
    if (!bridge_encode_group_column(
            (const aigen_raw_slice *)data_columns[column], bases[column], NULL,
            rows, bridge->group_domain[k], aligned + offsets[slot],
            &bridge->stream_maps[k], 0, &maximum)) {
      ok = 0;
      break;
    }
    data.range[slot] =
        (aigen_flow_range){0, bridge->stream_maps[k].count - 1u};
  }
  for (uint32_t index = 0; index < bridge->numeric_count && ok; ++index) {
    uint32_t column = bridge->numeric_col[index];
    if (column >= AIGEN_REL_MAX_COLUMNS || !data_columns[column] ||
        input_types[column] != bridge->numeric_type[index]) {
      ok = 0;
      break;
    }
    uint32_t slot = bridge->numeric_slot[index];
    data.column[slot] = data_columns[column];
  }
  uint64_t total_rows = bridge->stream_rows + rows;
  if (!ok)
    return bridge_stream_fail(bridge);
  io->rows = rows;
  for (unsigned column = 0; column < AIGEN_FLOW_COLUMNS; ++column)
    io->input[column] = data.column[column];
  bridge->aggregate(io);
  bridge->stream_rows = total_rows;
  bridge->encoded_rows += rows;
  return 1;
}

int aigen_rel_flow_group_stream_finish(
    struct lane_flow_group_bridge *bridge, const aigen_rel_plan *plan,
    uint32_t node_index, aigen_flow_io *io, aigen_rel_table *output,
    char *error, size_t capacity) {
  if (!bridge || !bridge->stream_active ||
      node_index != bridge->node_index || !io || !output)
    return 0;
  if (bridge->stream_rows == 0)
    return bridge_stream_fail(bridge);
  bridge->finalize(io);
  const aigen_rel_node *node = &plan->node[node_index];
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  for (uint32_t k = 0; k < bridge->group_count; ++k)
    bases[k] = bridge->stream_base[k];
  if (bridge_materialize(bridge, node, bridge->stream_maps, bases,
                         &io->result, output, error, capacity) < 0)
    return bridge_stream_fail(bridge);
  bridge->stream_active = 0;
  bridge->used++;
  return 1;
}

void aigen_rel_flow_group_release(struct lane_flow_group_bridge *bridge) {
  free(bridge);
}

void aigen_rel_flow_group_stats(const struct lane_flow_group_bridge *bridge,
                                aigen_rel_flow_bridge_stats *out) {
  if (!out)
    return;
  memset(out, 0, sizeof(*out));
  if (!bridge)
    return;
  out->attempts = bridge->attempts;
  out->used = bridge->used;
  out->fallbacks = bridge->fallbacks;
  out->encoded_rows = bridge->encoded_rows;
}
