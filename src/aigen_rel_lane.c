#include "aigen_rel_lane.h"
#include "aigen_rel_policy.h"
#include "aigen_rel_exec.h"
#include "jitkit_ir.h"

#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>

static void lane_error(char *error, size_t capacity, const char *message) {
  if (error && capacity)
    snprintf(error, capacity, "%s", message);
}

uint64_t aigen_rel_hash_bytes(const char *data, uint32_t length) {
  uint64_t hash = 0xcbf29ce484222325ull;
  if (length == 0)
    return hash;
  if (length == 1) {
    hash ^= (unsigned char)data[0];
    return hash * 0x100000001b3ull;
  }
  for (uint32_t index = 0; index < length; ++index) {
    hash ^= (unsigned char)data[index];
    hash *= 0x100000001b3ull;
  }
  return hash;
}

int32_t aigen_rel_key_equal(const char *left, uint32_t left_length,
                            const char *right, uint32_t right_length) {
  if (left_length != right_length)
    return 0;
  if (left_length == 0)
    return 1;
  if (left_length == 1)
    return left[0] == right[0];
  if (left_length >= 8 && left_length <= 16) {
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
    return left_last == right_last;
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

static const char *rel_expr_str_base(const aigen_rel_plan *plan,
                                     uint32_t index,
                                     const aigen_rel_table *table) {
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_COLUMN)
    return table->base[expr->column];
  if (expr->kind == AIGEN_REL_EXPR_STR_SUBSTR)
    return rel_expr_str_base(plan, expr->left, table);
  return NULL;
}

int aigen_rel_lane_release(aigen_rel_lane *lane, char *error,
                           size_t capacity) {
  if (!lane)
    return 1;
  int ok = 1;
  if (lane->engine) {
    jitkit_ledger final = {0};
    jitkit_status status = jitkit_destroy(lane->engine, &final, error,
                                          capacity);
    lane->engine = NULL;
    ok = status == JITKIT_OK && !final.mapping_live && !final.mapping_bytes;
  }
  free(lane);
  return ok;
}

int aigen_rel_lane_prepare(const aigen_rel_plan *plan, int native,
                           aigen_rel_lane **out, char *error,
                           size_t capacity) {
  if (out)
    *out = NULL;
  if (!plan || !out) {
    lane_error(error, capacity, "rel lane: invalid arguments");
    return 0;
  }
  aigen_rel_lane *lane = calloc(1, sizeof(*lane));
  if (!lane) {
    lane_error(error, capacity, "rel lane: allocation failed");
    return 0;
  }
  jitkit_config config = {0};
  /* Point-relational kernels are memory-bound; O1-O3 adds ~69 ms of prep
   * without changing the measured execution time. */
  config.opt_level = 0;
  config.max_object_bytes = 8u << 20;
  jitkit_target_info host;
  if (native) {
    if (jitkit_target_host(&host, error, capacity) != JITKIT_OK) {
      free(lane);
      return 0;
    }
    config.triple = host.triple;
    config.cpu = host.cpu;
    config.features = host.features;
  }
  if (jitkit_create(&config, &lane->engine, error, capacity) != JITKIT_OK) {
    free(lane);
    return 0;
  }
  if (jitkit_add_host_symbol(lane->engine, "memcpy", (void *)&memcpy, error,
                             capacity) != JITKIT_OK ||
      jitkit_add_host_symbol(lane->engine, "memset", (void *)&memset, error,
                             capacity) != JITKIT_OK ||
      jitkit_add_host_symbol(lane->engine, "memcmp", (void *)&memcmp, error,
                             capacity) != JITKIT_OK ||
      jitkit_add_host_symbol(lane->engine, "aigen_rel_hash_bytes",
                             (void *)&aigen_rel_hash_bytes, error,
                             capacity) != JITKIT_OK ||
      jitkit_add_host_symbol(lane->engine, "aigen_rel_key_equal",
                             (void *)&aigen_rel_key_equal, error,
                             capacity) != JITKIT_OK ||
      jitkit_add_host_symbol(lane->engine, "aigen_rel_date_year",
                             (void *)&aigen_rel_date_year, error,
                             capacity) != JITKIT_OK ||
      jitkit_add_host_symbol(lane->engine, "aigen_rel_like_bytes",
                             (void *)&aigen_rel_like_bytes, error,
                             capacity) != JITKIT_OK ||
      jitkit_add_host_symbol(lane->engine, "aigen_rel_like_program_bytes",
                             (void *)&aigen_rel_like_program_bytes, error,
                             capacity) != JITKIT_OK)
    goto fail;
  LLVMContextRef context = LLVMContextCreate();
  const char *problem = NULL;
  LLVMModuleRef module = aigen_rel_codegen(plan, context, &problem);
  if (!module) {
    lane_error(error, capacity, problem ? problem : "rel codegen failed");
    LLVMContextDispose(context);
    goto fail;
  }
  jitkit_status status =
      jitkit_add_module(lane->engine, module, error, capacity);
  LLVMDisposeModule(module);
  LLVMContextDispose(context);
  if (status != JITKIT_OK)
    goto fail;
  for (uint32_t node = 0; node < plan->node_count; ++node) {
    char name[48];
    void *entry = NULL;
    switch (plan->node[node].kind) {
    case AIGEN_REL_NODE_FILTER:
      snprintf(name, sizeof name, "rel_filter_%u", node);
      if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
          JITKIT_OK)
        goto fail;
      lane->filter[node] = (aigen_rel_kernel_fn)entry;
      break;
    case AIGEN_REL_NODE_PROJECT:
      snprintf(name, sizeof name, "rel_project_%u", node);
      if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
          JITKIT_OK)
        goto fail;
      lane->project[node] = (aigen_rel_kernel_fn)entry;
      break;
    case AIGEN_REL_NODE_JOIN:
      snprintf(name, sizeof name, "rel_join_build_%u", node);
      if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
          JITKIT_OK)
        goto fail;
      lane->join_build[node] = (aigen_rel_kernel_fn)entry;
      snprintf(name, sizeof name, "rel_join_probe_%u", node);
      entry = NULL;
      if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
          JITKIT_OK)
        goto fail;
      lane->join_probe[node] = (aigen_rel_kernel_fn)entry;
      break;
    case AIGEN_REL_NODE_GROUP:
      snprintf(name, sizeof name, "rel_group_%u", node);
      if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
          JITKIT_OK)
        goto fail;
      lane->group[node] = (aigen_rel_kernel_fn)entry;
      break;
    case AIGEN_REL_NODE_SCAN:
    case AIGEN_REL_NODE_TOPN:
      break;
    }
  }
  jitkit_target_read(lane->engine, &lane->target);
  jitkit_ledger_read(lane->engine, &lane->ledger);
  *out = lane;
  return 1;

fail:
  {
    char teardown[256];
    (void)aigen_rel_lane_release(lane, teardown, sizeof teardown);
  }
  return 0;
}

static int lane_project(aigen_rel_lane *lane, const aigen_rel_plan *plan,
                        aigen_rel_state *state, uint32_t node_index,
                        aigen_rel_node_profile *profile, char *error,
                        size_t capacity) {
  const aigen_rel_node *node = &plan->node[node_index];
  const aigen_rel_table *input = &state->table[node->u.project.input];
  aigen_rel_table *output = &state->table[node_index];
  if (profile) {
    profile->input_rows = input->rows;
    profile->mode = input->selection != NULL;
  }
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  for (uint32_t c = 0; c < node->out_count; ++c) {
    uint32_t expr = node->u.project.expr[c];
    if (node->out_types[c] == AIGEN_REL_TYPE_STR)
      bases[c] = rel_expr_str_base(plan, expr, input);
  }
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             input->rows, bases, error, capacity))
    return 0;
  state->table_owned[node_index] = 1;
  aigen_rel_io io;
  memset(&io, 0, sizeof(io));
  io.in_rows = input->rows;
  io.in_sel = input->selection;
  for (uint32_t c = 0; c < input->column_count; ++c) {
    io.in_col[c] = input->data[c];
    io.in_base[c] = input->base[c];
  }
  for (uint32_t c = 0; c < output->column_count; ++c)
    io.out_col[c] = output->data[c];
  io.out_rows = 0;
  lane->project[node_index](&io);
  output->rows = io.out_rows;
  return 1;
}

static int lane_join(aigen_rel_lane *lane, const aigen_rel_plan *plan,
                     aigen_rel_state *state, uint32_t node_index,
                     aigen_rel_node_profile *profile, char *error,
                     size_t capacity) {
  const aigen_rel_node *node = &plan->node[node_index];
  const aigen_rel_table *left = &state->table[node->u.join.left];
  const aigen_rel_table *right = &state->table[node->u.join.right];
  if (profile) {
    profile->input_rows = left->rows;
    profile->build_rows = right->rows;
    profile->probe_rows = left->rows;
  }
  if (right->rows >= UINT32_MAX || left->rows >= UINT32_MAX) {
    lane_error(error, capacity,
               "rel lane: join row count exceeds i32 slot space");
    return 0;
  }
  uint64_t hash_capacity =
      aigen_rel_policy_join_buckets(right->rows, left->rows);
  if (profile)
    profile->buckets = hash_capacity;
  size_t slots_bytes = (size_t)hash_capacity * sizeof(uint32_t);
  size_t next_bytes = (size_t)right->rows * sizeof(uint32_t);
  int slots_mapped = 0, next_mapped = 0;
  uint32_t *slots = aigen_rel_buffer_calloc(slots_bytes, &slots_mapped);
  uint32_t *next = aigen_rel_buffer_alloc(next_bytes, &next_mapped);
  if (!slots || (right->rows && !next)) {
    aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
    aigen_rel_buffer_free(next, next_bytes, next_mapped);
    lane_error(error, capacity, "rel lane: join scratch allocation failed");
    return 0;
  }
  aigen_rel_io io;
  memset(&io, 0, sizeof(io));
  io.in_rows = left->rows;
  io.build_rows = right->rows;
  io.in_sel = left->selection;
  io.build_sel = right->selection;
  for (uint32_t c = 0; c < left->column_count; ++c) {
    io.in_col[c] = left->data[c];
    io.in_base[c] = left->base[c];
  }
  for (uint32_t c = 0; c < right->column_count; ++c) {
    io.build_col[c] = right->data[c];
    io.build_base[c] = right->base[c];
  }
  io.hash_slots = slots;
  io.build_next = next;
  io.hash_mask = hash_capacity - 1u;
  lane->join_build[node_index](&io);
  uint64_t max_chain = 0;
  for (uint64_t slot = 0; slot < hash_capacity; ++slot) {
    uint64_t length = 0;
    uint32_t index = slots[slot];
    while (index != 0) {
      length++;
      index = next[index - 1u];
    }
    if (length > max_chain)
      max_chain = length;
  }
  uint64_t out_capacity = 0;
  if (node->u.join.kind == AIGEN_REL_JOIN_INNER ||
      node->u.join.kind == AIGEN_REL_JOIN_LEFT) {
    uint64_t fanout = max_chain ? max_chain : 1u;
    if (left->rows > UINT64_MAX / fanout) {
      aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
      aigen_rel_buffer_free(next, next_bytes, next_mapped);
      lane_error(error, capacity, "rel lane: join output overflow");
      return 0;
    }
    out_capacity = left->rows * fanout;
  } else {
    out_capacity = left->rows;
  }
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  if (node->u.join.kind == AIGEN_REL_JOIN_INNER ||
      node->u.join.kind == AIGEN_REL_JOIN_LEFT) {
    for (uint32_t c = 0; c < node->out_count; ++c) {
      uint32_t side = node->u.join.out_side[c];
      uint32_t source_col = node->u.join.out_column[c];
      const aigen_rel_table *source = side == 0 ? left : right;
      bases[c] = source->base[source_col] ? source->base[source_col] : "";
    }
  } else {
    for (uint32_t c = 0; c < node->out_count; ++c)
      bases[c] = left->base[c];
  }
  aigen_rel_table *output = &state->table[node_index];
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             out_capacity, bases, error, capacity)) {
    aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
    aigen_rel_buffer_free(next, next_bytes, next_mapped);
    return 0;
  }
  state->table_owned[node_index] = 1;
  for (uint32_t c = 0; c < node->out_count; ++c)
    io.out_col[c] = output->data[c];
  io.out_rows = 0;
  lane->join_probe[node_index](&io);
  if (io.out_rows > out_capacity) {
    aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
    aigen_rel_buffer_free(next, next_bytes, next_mapped);
    lane_error(error, capacity, "rel lane: join exceeded output capacity");
    return 0;
  }
  output->rows = io.out_rows;
  aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
  aigen_rel_buffer_free(next, next_bytes, next_mapped);
  return 1;
}

static int group_input_sorted(const aigen_rel_plan *plan,
                               const aigen_rel_node *node,
                               const aigen_rel_table *input) {
  if (node->u.group.group_count != 1)
    return 0;
  uint32_t key_expr = node->u.group.group_key[0];
  if (key_expr >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[key_expr];
  if (expr->kind != AIGEN_REL_EXPR_COLUMN || expr->column >= input->column_count)
    return 0;
  uint32_t column = expr->column;
  if (!input->data[column] || input->rows < 2)
    return 0;
  const uint64_t *selection = input->selection;
  aigen_rel_type type = input->types[column];
  if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE) {
    const int32_t *values = input->data[column];
    int32_t previous = values[selection ? selection[0] : 0];
    for (uint64_t row = 1; row < input->rows; ++row) {
      int32_t value = values[selection ? selection[row] : row];
      if (value < previous)
        return 0;
      previous = value;
    }
    return 1;
  }
  if (type == AIGEN_REL_TYPE_I64 || type == AIGEN_REL_TYPE_DEC2 ||
      type == AIGEN_REL_TYPE_DEC4 || type == AIGEN_REL_TYPE_DEC6) {
    const int64_t *values = input->data[column];
    int64_t previous = values[selection ? selection[0] : 0];
    for (uint64_t row = 1; row < input->rows; ++row) {
      int64_t value = values[selection ? selection[row] : row];
      if (value < previous)
        return 0;
      previous = value;
    }
    return 1;
  }
  return 0;
}

static int lane_group(aigen_rel_lane *lane, const aigen_rel_plan *plan,
                      aigen_rel_state *state, uint32_t node_index,
                      aigen_rel_node_profile *profile, char *error,
                      size_t capacity) {
  const aigen_rel_node *node = &plan->node[node_index];
  const aigen_rel_table *input = &state->table[node->u.group.input];
  if (input->rows >= UINT32_MAX) {
    lane_error(error, capacity,
               "rel lane: group row count exceeds i32 slot space");
    return 0;
  }
  int sorted = group_input_sorted(plan, node, input);
  aigen_rel_group_mode mode = aigen_rel_policy_group_mode(sorted);
  if (profile) {
    profile->input_rows = input->rows;
    profile->mode = mode == AIGEN_REL_GROUP_MODE_SORTED ? 1u : 0u;
  }
  uint64_t hash_capacity = 1;
  size_t slots_bytes = 0;
  int slots_mapped = 0;
  uint32_t *slots = NULL;
  if (!sorted) {
    hash_capacity = aigen_rel_policy_group_buckets(input->rows);
    if (profile)
      profile->buckets = hash_capacity;
    slots_bytes = (size_t)hash_capacity * sizeof(uint32_t);
    slots = aigen_rel_buffer_calloc(slots_bytes, &slots_mapped);
    if (!slots) {
      aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
      lane_error(error, capacity, "rel lane: group scratch allocation failed");
      return 0;
    }
  }
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  for (uint32_t k = 0; k < node->u.group.group_count; ++k) {
    if (node->out_types[k] == AIGEN_REL_TYPE_STR)
      bases[k] = rel_expr_str_base(plan, node->u.group.group_key[k], input);
  }
  aigen_rel_table *output = &state->table[node_index];
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             input->rows, bases, error, capacity)) {
    aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
    return 0;
  }
  state->table_owned[node_index] = 1;
  aigen_rel_io io;
  memset(&io, 0, sizeof(io));
  io.in_rows = input->rows;
  io.in_sel = input->selection;
  for (uint32_t c = 0; c < input->column_count; ++c) {
    io.in_col[c] = input->data[c];
    io.in_base[c] = input->base[c];
  }
  for (uint32_t c = 0; c < output->column_count; ++c)
    io.out_col[c] = output->data[c];
  io.group_slots = slots;
  io.group_mask = hash_capacity - 1u;
  io.group_cache = (uint64_t)(mode == AIGEN_REL_GROUP_MODE_SORTED);
  io.out_rows = 0;
  lane->group[node_index](&io);
  output->rows = io.out_rows;
  aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
  return 1;
}

static int lane_filter(aigen_rel_lane *lane, const aigen_rel_plan *plan,
                       aigen_rel_state *state, uint32_t node_index,
                       aigen_rel_node_profile *profile, char *error,
                       size_t capacity) {
  const aigen_rel_node *node = &plan->node[node_index];
  const aigen_rel_table *input = &state->table[node->u.filter.input];
  aigen_rel_table *output = &state->table[node_index];
  if (profile) {
    profile->input_rows = input->rows;
    profile->mode = 1;
  }
  memset(output, 0, sizeof(*output));
  output->column_count = node->out_count;
  for (uint32_t c = 0; c < node->out_count; ++c) {
    output->types[c] = node->out_types[c];
    output->data[c] = input->data[c];
    output->base[c] = input->base[c];
  }
  if (input->rows > (uint64_t)(SIZE_MAX / sizeof(uint64_t))) {
    lane_error(error, capacity, "rel lane: filter selection overflow");
    return 0;
  }
  if (input->rows > 0) {
    size_t bytes = (size_t)input->rows * sizeof(uint64_t);
    int mapped = 0;
    output->selection = aigen_rel_buffer_alloc(bytes, &mapped);
    if (!output->selection) {
      lane_error(error, capacity, "rel lane: filter selection allocation failed");
      return 0;
    }
    output->selection_capacity = input->rows;
    output->selection_mapped = (uint8_t)mapped;
  }
  aigen_rel_io io;
  memset(&io, 0, sizeof(io));
  io.in_rows = input->rows;
  io.in_sel = input->selection;
  io.out_sel = output->selection;
  for (uint32_t c = 0; c < input->column_count; ++c) {
    io.in_col[c] = input->data[c];
    io.in_base[c] = input->base[c];
  }
  io.out_rows = 0;
  lane->filter[node_index](&io);
  output->rows = io.out_rows;
  if (profile)
    profile->selected_output = 1;
  return 1;
}

static int lane_scan_filter_target(const aigen_rel_plan *plan,
                                   uint32_t scan_node, uint32_t *filter_node) {
  uint32_t found = AIGEN_REL_INVALID;
  uint32_t consumers = 0;
  for (uint32_t node_index = 0; node_index < plan->node_count; ++node_index) {
    const aigen_rel_node *node = &plan->node[node_index];
    uint32_t inputs[2] = {AIGEN_REL_INVALID, AIGEN_REL_INVALID};
    switch (node->kind) {
    case AIGEN_REL_NODE_FILTER:
      inputs[0] = node->u.filter.input;
      break;
    case AIGEN_REL_NODE_PROJECT:
      inputs[0] = node->u.project.input;
      break;
    case AIGEN_REL_NODE_JOIN:
      inputs[0] = node->u.join.left;
      inputs[1] = node->u.join.right;
      break;
    case AIGEN_REL_NODE_GROUP:
      inputs[0] = node->u.group.input;
      break;
    case AIGEN_REL_NODE_TOPN:
      inputs[0] = node->u.topn.input;
      break;
    case AIGEN_REL_NODE_SCAN:
      break;
    }
    for (uint32_t slot = 0; slot < 2; ++slot) {
      if (inputs[slot] == scan_node) {
        found = node_index;
        consumers++;
      }
    }
  }
  if (consumers != 1 || found == AIGEN_REL_INVALID ||
      plan->node[found].kind != AIGEN_REL_NODE_FILTER)
    return 0;
  *filter_node = found;
  return 1;
}

static uint64_t lane_now_ns(void) {
  struct timespec value;
  clock_gettime(CLOCK_MONOTONIC_RAW, &value);
  return (uint64_t)value.tv_sec * 1000000000ull + (uint64_t)value.tv_nsec;
}

static void lane_compact_tile(aigen_rel_table *output,
                              const aigen_raw_tile *tile,
                              const uint64_t *selected, uint64_t count,
                              uint64_t target_offset) {
  if (count == 0)
    return;
  for (uint32_t column = 0; column < output->column_count; ++column) {
    switch (output->types[column]) {
    case AIGEN_REL_TYPE_I32:
    case AIGEN_REL_TYPE_DATE: {
      const int32_t *source = tile->data[column];
      int32_t *target = output->data[column];
      for (uint64_t index = 0; index < count; ++index)
        target[target_offset + index] = source[selected[index]];
      break;
    }
    case AIGEN_REL_TYPE_I64:
    case AIGEN_REL_TYPE_DEC2:
    case AIGEN_REL_TYPE_DEC4:
    case AIGEN_REL_TYPE_DEC6: {
      const int64_t *source = tile->data[column];
      int64_t *target = output->data[column];
      for (uint64_t index = 0; index < count; ++index)
        target[target_offset + index] = source[selected[index]];
      break;
    }
    case AIGEN_REL_TYPE_F64: {
      const double *source = tile->data[column];
      double *target = output->data[column];
      for (uint64_t index = 0; index < count; ++index)
        target[target_offset + index] = source[selected[index]];
      break;
    }
    case AIGEN_REL_TYPE_STR: {
      const aigen_raw_slice *source = tile->data[column];
      aigen_raw_slice *target = output->data[column];
      for (uint64_t index = 0; index < count; ++index)
        target[target_offset + index] = source[selected[index]];
      break;
    }
    }
  }
}

static int lane_scan_filter_execute(
    aigen_rel_lane *lane, const aigen_rel_plan *plan, aigen_rel_state *state,
    uint32_t scan_node, uint32_t filter_node,
    aigen_rel_node_profile *scan_profile,
    aigen_rel_node_profile *filter_profile, char *error, size_t capacity) {
  const aigen_rel_node *scan_spec = &plan->node[scan_node];
  const aigen_rel_node *filter_spec = &plan->node[filter_node];
  aigen_raw_column columns[AIGEN_REL_MAX_COLUMNS];
  if (!aigen_rel_build_raw_columns(scan_spec, columns)) {
    lane_error(error, capacity, "rel lane: invalid scan node");
    return -1;
  }
  aigen_raw_tile_reader *reader = NULL;
  if (!aigen_raw_tile_open(scan_spec->u.scan.path, columns,
                           scan_spec->u.scan.column_count,
                           scan_spec->u.scan.field_count,
                           AIGEN_REL_SCAN_FILTER_TILE_ROWS, &reader, error,
                           capacity))
    return -1;
  int profiling = scan_profile != NULL || filter_profile != NULL;
  uint64_t parse_ns = 0;
  uint64_t filter_ns = 0;
  uint64_t selected[AIGEN_REL_SCAN_FILTER_TILE_ROWS];
  aigen_raw_tile tile;
  uint64_t parse_start = profiling ? lane_now_ns() : 0;
  int got = aigen_raw_tile_next(reader, &tile, error, capacity);
  if (profiling)
    parse_ns += lane_now_ns() - parse_start;
  if (got < 0) {
    aigen_raw_tile_close(reader);
    return -1;
  }
  if (got == 0) {
    aigen_raw_tile_close(reader);
    return 0;
  }
  aigen_rel_io io;
  memset(&io, 0, sizeof(io));
  io.in_rows = tile.rows;
  for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
    io.in_col[column] = tile.data[column];
    io.in_base[column] = tile.base;
  }
  io.out_sel = selected;
  uint64_t filter_start = profiling ? lane_now_ns() : 0;
  lane->filter[filter_node](&io);
  uint64_t first_passed = io.out_rows;
  if (!aigen_rel_policy_scan_filter_fuse(tile.rows, first_passed)) {
    if (profiling)
      filter_ns += lane_now_ns() - filter_start;
    aigen_raw_tile_close(reader);
    return 0;
  }
  uint64_t row_bound = aigen_raw_tile_row_bound(reader);
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  for (uint32_t column = 0; column < scan_spec->out_count; ++column)
    bases[column] = tile.base;
  aigen_rel_table *output = &state->table[filter_node];
  if (!aigen_rel_table_alloc(output, filter_spec->out_types,
                             filter_spec->out_count, row_bound, bases, error,
                             capacity)) {
    aigen_raw_tile_close(reader);
    return -1;
  }
  state->table_owned[filter_node] = 1;
  if (row_bound > UINT64_MAX / sizeof(uint64_t)) {
    lane_error(error, capacity, "rel lane: fused selection overflow");
    aigen_raw_tile_close(reader);
    return -1;
  }
  int selection_mapped = 0;
  output->selection =
      aigen_rel_buffer_alloc((size_t)(row_bound * sizeof(uint64_t)),
                             &selection_mapped);
  if (!output->selection) {
    lane_error(error, capacity, "rel lane: fused selection allocation failed");
    aigen_raw_tile_close(reader);
    return -1;
  }
  output->selection_capacity = row_bound;
  output->selection_mapped = (uint8_t)selection_mapped;
  lane_compact_tile(output, &tile, selected, first_passed, 0);
  for (uint64_t index = 0; index < first_passed; ++index)
    output->selection[index] = index;
  output->rows = first_passed;
  uint64_t total_rows = tile.rows;
  uint64_t total_passed = first_passed;
  if (profiling)
    filter_ns += lane_now_ns() - filter_start;
  for (;;) {
    if (profiling)
      parse_start = lane_now_ns();
    got = aigen_raw_tile_next(reader, &tile, error, capacity);
    if (profiling)
      parse_ns += lane_now_ns() - parse_start;
    if (got < 0) {
      aigen_raw_tile_close(reader);
      return -1;
    }
    if (got == 0)
      break;
    memset(&io, 0, sizeof(io));
    io.in_rows = tile.rows;
    for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
      io.in_col[column] = tile.data[column];
      io.in_base[column] = tile.base;
    }
    io.out_sel = selected;
    if (profiling)
      filter_start = lane_now_ns();
    lane->filter[filter_node](&io);
    uint64_t passed = io.out_rows;
    if (passed > output->capacity - output->rows) {
      lane_error(error, capacity, "rel lane: fused scan row bound exceeded");
      aigen_raw_tile_close(reader);
      return -1;
    }
    uint64_t previous_rows = output->rows;
    lane_compact_tile(output, &tile, selected, passed, previous_rows);
    for (uint64_t index = 0; index < passed; ++index)
      output->selection[previous_rows + index] = previous_rows + index;
    output->rows += passed;
    total_rows += tile.rows;
    total_passed += passed;
    if (profiling)
      filter_ns += lane_now_ns() - filter_start;
  }
  aigen_raw_table *kept = aigen_raw_tile_take_table(reader);
  aigen_raw_tile_close(reader);
  if (kept)
    state->raw[scan_node] = kept;
  if (scan_profile) {
    scan_profile->input_rows = 0;
    scan_profile->output_rows = total_rows;
    scan_profile->mode = 1;
    scan_profile->elapsed_ns = parse_ns;
  }
  if (filter_profile) {
    filter_profile->node_index = filter_node;
    filter_profile->kind = AIGEN_REL_NODE_FILTER;
    filter_profile->input_rows = total_rows;
    filter_profile->output_rows = total_passed;
    filter_profile->elapsed_ns = filter_ns;
    filter_profile->mode = AIGEN_REL_FILTER_MODE_FUSED;
    filter_profile->selected_output = 1;
  }
  return 1;
}

static int lane_run_internal(aigen_rel_lane *lane,
                             const aigen_rel_plan *plan,
                             aigen_rel_result *result,
                             aigen_rel_profile *profile, char *error,
                             size_t capacity) {
  if (result)
    memset(result, 0, sizeof(*result));
  if (!lane || !plan || !result) {
    lane_error(error, capacity, "rel lane: invalid run arguments");
    return 0;
  }
  struct timespec run_start, run_end;
  if (profile) {
    memset(profile, 0, sizeof(*profile));
    profile->node_count = plan->node_count;
    clock_gettime(CLOCK_MONOTONIC_RAW, &run_start);
  }
  aigen_rel_state *state = NULL;
  if (!aigen_rel_state_create(plan, &state, error, capacity))
    return 0;
  uint8_t skip_node[AIGEN_REL_MAX_NODES] = {0};
  for (uint32_t node_index = 0; node_index < plan->node_count; ++node_index) {
    if (skip_node[node_index])
      continue;
    const aigen_rel_node *node = &plan->node[node_index];
    aigen_rel_node_profile *node_profile =
        profile ? &profile->node[node_index] : NULL;
    struct timespec node_start, node_end;
    if (node_profile) {
      node_profile->node_index = node_index;
      node_profile->kind = (uint32_t)node->kind;
      if (node->kind == AIGEN_REL_NODE_TOPN) {
        uint64_t input_rows =
            state->table[node->u.topn.input].rows;
        node_profile->input_rows = input_rows;
        node_profile->limit = node->u.topn.limit;
        node_profile->mode =
            (uint32_t)aigen_rel_policy_topn_mode(
                input_rows, node->u.topn.limit, node->u.topn.key_count);
      }
      clock_gettime(CLOCK_MONOTONIC_RAW, &node_start);
    }
    int ok = 0;
    int fused_scan = 0;
    switch (node->kind) {
    case AIGEN_REL_NODE_SCAN: {
      uint32_t filter_node = AIGEN_REL_INVALID;
      if (lane_scan_filter_target(plan, node_index, &filter_node)) {
        int status = lane_scan_filter_execute(
            lane, plan, state, node_index, filter_node, node_profile,
            profile ? &profile->node[filter_node] : NULL, error, capacity);
        if (status < 0) {
          ok = 0;
        } else if (status > 0) {
          ok = 1;
          fused_scan = 1;
          skip_node[filter_node] = 1;
        } else {
          ok = aigen_rel_state_scan(state, node_index, error, capacity);
        }
      } else {
        ok = aigen_rel_state_scan(state, node_index, error, capacity);
      }
      break;
    }
    case AIGEN_REL_NODE_FILTER:
      ok = lane_filter(lane, plan, state, node_index, node_profile, error,
                       capacity);
      break;
    case AIGEN_REL_NODE_PROJECT:
      ok = lane_project(lane, plan, state, node_index, node_profile, error,
                        capacity);
      break;
    case AIGEN_REL_NODE_JOIN:
      ok = lane_join(lane, plan, state, node_index, node_profile, error,
                     capacity);
      break;
    case AIGEN_REL_NODE_GROUP:
      ok = lane_group(lane, plan, state, node_index, node_profile, error,
                      capacity);
      break;
    case AIGEN_REL_NODE_TOPN: {
      aigen_rel_table *output = &state->table[node_index];
      ok = aigen_rel_apply_topn(node, &state->table[node->u.topn.input],
                                output, error, capacity);
      if (ok)
        state->table_owned[node_index] = 1;
      break;
    }
    }
    if (node_profile && !fused_scan) {
      clock_gettime(CLOCK_MONOTONIC_RAW, &node_end);
      node_profile->elapsed_ns =
          (uint64_t)(node_end.tv_sec - node_start.tv_sec) * 1000000000ull +
          (uint64_t)(node_end.tv_nsec - node_start.tv_nsec);
      node_profile->output_rows = state->table[node_index].rows;
    }
    if (!ok) {
      aigen_rel_state_destroy(state);
      return 0;
    }
  }
  result->state = state;
  result->table = &state->table[plan->root];
  if (profile) {
    clock_gettime(CLOCK_MONOTONIC_RAW, &run_end);
    profile->execute_ns =
        (uint64_t)(run_end.tv_sec - run_start.tv_sec) * 1000000000ull +
        (uint64_t)(run_end.tv_nsec - run_start.tv_nsec);
  }
  return 1;
}

int aigen_rel_lane_run(aigen_rel_lane *lane, const aigen_rel_plan *plan,
                       aigen_rel_result *result, char *error,
                       size_t capacity) {
  return lane_run_internal(lane, plan, result, NULL, error, capacity);
}

int aigen_rel_lane_run_profile(aigen_rel_lane *lane,
                               const aigen_rel_plan *plan,
                               aigen_rel_result *result,
                               aigen_rel_profile *profile, char *error,
                               size_t capacity) {
  return lane_run_internal(lane, plan, result, profile, error, capacity);
}
