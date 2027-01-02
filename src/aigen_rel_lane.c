#include "aigen_rel_lane.h"
#include "aigen_rel_policy.h"
#include "aigen_rel_exec.h"
#include "aigen_rel_flow_bridge.h"
#include "aigen_rel_host.h"
#include "aigen_flow_alloc.h"
#include "aigen_rel_raw.h"
#include "jitkit_ir.h"

#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#define LANE_SCAN_POOL_ARENA_BYTES (4u << 20)
#define LANE_SCAN_POOL_SLOTS 8u

typedef struct lane_scan_pool {
  aigen_flow_buddy *buddy;
  aigen_flow_buddy_block blocks[LANE_SCAN_POOL_SLOTS];
  void *data[LANE_SCAN_POOL_SLOTS];
  aigen_raw_buffer_provider provider;
  uint64_t acquisitions;
  uint64_t releases;
} lane_scan_pool;

static void *lane_scan_pool_acquire(void *context, size_t bytes, char *error,
                                    size_t cap) {
  lane_scan_pool *pool = (lane_scan_pool *)context;
  if (!pool || !pool->buddy) {
    if (error && cap)
      snprintf(error, cap, "scan pool: unavailable");
    return NULL;
  }
  for (uint32_t slot = 0; slot < LANE_SCAN_POOL_SLOTS; ++slot) {
    if (pool->data[slot])
      continue;
    aigen_flow_buddy_block block = {0};
    if (!aigen_flow_buddy_acquire(pool->buddy, bytes, &block, error, cap))
      return NULL;
    void *data = aigen_flow_buddy_data(pool->buddy, &block);
    if (!data) {
      (void)aigen_flow_buddy_release(pool->buddy, &block);
      if (error && cap)
        snprintf(error, cap, "scan pool: buddy data lookup failed");
      return NULL;
    }
    pool->blocks[slot] = block;
    pool->data[slot] = data;
    pool->acquisitions++;
    return data;
  }
  if (error && cap)
    snprintf(error, cap, "scan pool: exhausted");
  return NULL;
}

static void lane_scan_pool_release(void *context, void *block) {
  lane_scan_pool *pool = (lane_scan_pool *)context;
  if (!pool || !pool->buddy || !block)
    return;
  for (uint32_t slot = 0; slot < LANE_SCAN_POOL_SLOTS; ++slot) {
    if (pool->data[slot] != block)
      continue;
    (void)aigen_flow_buddy_release(pool->buddy, &pool->blocks[slot]);
    pool->data[slot] = NULL;
    pool->blocks[slot] = (aigen_flow_buddy_block){0};
    pool->releases++;
    return;
  }
}

typedef struct {
  uint32_t count;
  uint32_t source[AIGEN_REL_MAX_COLUMNS];
  uint32_t out_index[AIGEN_REL_MAX_COLUMNS];
} lane_host_copy_group;

typedef struct {
  uint32_t kind;
  uint32_t wide;
  uint32_t left_key_column;
  uint32_t right_key_column;
  uint32_t out_count;
  lane_host_copy_group left4;
  lane_host_copy_group left8;
  lane_host_copy_group right4;
  lane_host_copy_group right8;
} lane_host_join;

static int lane_host_join_compile(const aigen_rel_plan *plan,
                                  uint32_t node_index, lane_host_join *out);

static void lane_error(char *error, size_t capacity, const char *message) {
  if (error && capacity)
    snprintf(error, capacity, "%s", message);
}

static inline uint64_t lane_hash_bytes_inline(const char *data,
                                              uint32_t length) {
  uint64_t hash = 0xcbf29ce484222325ull;
  if (length == 0)
    return hash;
  if (length == 1) {
    hash ^= (unsigned char)data[0];
    return hash * 0x100000001b3ull;
  }
  hash ^= (uint64_t)length;
  uint32_t offset = 0;
  while (length - offset >= 8) {
    uint64_t word;
    memcpy(&word, data + offset, sizeof(word));
    hash ^= word;
    hash *= 0x100000001b3ull;
    hash ^= hash >> 29;
    offset += 8;
  }
  if (length - offset >= 4) {
    uint32_t word;
    memcpy(&word, data + offset, sizeof(word));
    hash ^= word;
    hash *= 0x100000001b3ull;
    hash ^= hash >> 29;
    offset += 4;
  }
  uint32_t remaining = length - offset;
  uint32_t tail = 0;
  if (remaining >= 2) {
    uint16_t word;
    memcpy(&word, data + offset, sizeof(word));
    tail = word;
    offset += 2;
    remaining -= 2;
  }
  if (remaining != 0)
    tail = (tail << 8) | (unsigned char)data[offset];
  hash ^= (uint64_t)tail;
  hash *= 0x100000001b3ull;
  hash ^= hash >> 29;
  return hash;
}

uint64_t aigen_rel_hash_bytes(const char *data, uint32_t length) {
  return lane_hash_bytes_inline(data, length);
}

static inline int lane_key_equal_inline(const char *left, uint32_t left_length,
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
    if (left_length <= 16)
      return 1;
    uint64_t left_mid, right_mid;
    memcpy(&left_mid, left + left_length - 16, sizeof left_mid);
    memcpy(&right_mid, right + right_length - 16, sizeof right_mid);
    return left_mid == right_mid;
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

int32_t aigen_rel_key_equal(const char *left, uint32_t left_length,
                            const char *right, uint32_t right_length) {
  return lane_key_equal_inline(left, left_length, right, right_length);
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
  for (uint32_t node = 0; node < AIGEN_REL_MAX_NODES; ++node) {
    free(lane->host_filter[node]);
    free(lane->host_project[node]);
    free(lane->host_probe[node]);
  }
  if (lane->scan_pool) {
    if (lane->scan_pool->buddy) {
      char pool_error[128] = {0};
      if (!aigen_flow_buddy_destroy(lane->scan_pool->buddy, pool_error,
                                    sizeof pool_error))
        ok = 0;
      lane->scan_pool->buddy = NULL;
    }
    free(lane->scan_pool);
    lane->scan_pool = NULL;
  }
  aigen_rel_flow_group_release(lane->flow_group);
  lane->flow_group = NULL;
  free(lane);
  return ok;
}

void aigen_rel_lane_scan_pool_stats(const aigen_rel_lane *lane,
                                    aigen_rel_scan_pool_stats *out) {
  if (!out)
    return;
  memset(out, 0, sizeof(*out));
  if (!lane || !lane->scan_pool || !lane->scan_pool->buddy)
    return;
  aigen_flow_buddy_stats stats =
      aigen_flow_buddy_stats_read(lane->scan_pool->buddy);
  out->reserved_bytes = stats.reserved_bytes;
  out->live_blocks = stats.live_blocks;
  out->peak_live_bytes = stats.peak_live_bytes;
  out->acquisitions = lane->scan_pool->acquisitions;
  out->releases = lane->scan_pool->releases;
  out->buddy_reused_allocations = stats.reused_allocations;
  out->buddy_backing_allocations = stats.backing_allocations;
}

void aigen_rel_lane_flow_bridge_stats(const aigen_rel_lane *lane,
                                      aigen_rel_flow_bridge_stats *out) {
  if (!out)
    return;
  memset(out, 0, sizeof(*out));
  if (lane && lane->flow_group)
    aigen_rel_flow_group_stats(lane->flow_group, out);
}

static int lane_join_2key_host_supported(const aigen_rel_plan *plan,
                                        uint32_t node_index);

static int lane_plan_needs_jit(const aigen_rel_plan *plan) {
  for (uint32_t node = 0; node < plan->node_count; ++node) {
    switch (plan->node[node].kind) {
    case AIGEN_REL_NODE_FILTER: {
      aigen_rel_host_filter host_filter;
      if (!aigen_rel_host_filter_compile(plan, node, &host_filter))
        return 1;
      break;
    }
    case AIGEN_REL_NODE_PROJECT: {
      aigen_rel_host_project host_project;
      if (!aigen_rel_host_project_compile(plan, node, &host_project))
        return 1;
      break;
    }
    case AIGEN_REL_NODE_JOIN:
      if (aigen_rel_join_host_only(plan, node) ||
          lane_join_2key_host_supported(plan, node))
        break;
      if (!aigen_rel_join_host_build(plan, node, 0))
        return 1;
      if (!aigen_rel_join_host_probe_supported(plan, node))
        return 1;
      if (aigen_rel_join_swap_emit(plan, node))
        return 1;
      break;
    case AIGEN_REL_NODE_GROUP:
      if (!aigen_rel_group_host_only(plan, node))
        return 1;
      break;
    case AIGEN_REL_NODE_SCAN:
    case AIGEN_REL_NODE_TOPN:
      break;
    }
  }
  return 0;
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
  lane->scan_pool = calloc(1, sizeof(*lane->scan_pool));
  if (!lane->scan_pool) {
    lane_error(error, capacity, "rel lane: scan pool allocation failed");
    free(lane);
    return 0;
  }
  if (!aigen_flow_buddy_create(LANE_SCAN_POOL_ARENA_BYTES,
                               &lane->scan_pool->buddy, error, capacity)) {
    free(lane->scan_pool);
    free(lane);
    return 0;
  }
  lane->scan_pool->provider.context = lane->scan_pool;
  lane->scan_pool->provider.acquire = lane_scan_pool_acquire;
  lane->scan_pool->provider.release = lane_scan_pool_release;
  jitkit_config config = {0};
  /* Point-relational kernels are memory-bound; O1-O3 adds ~69 ms of prep
   * without changing the measured execution time. Promote loop allocas with
   * mem2reg only so generated kernels stay close to SSA at minimal prep. */
  config.opt_level = 0;
  config.pipeline = "function(mem2reg)";
  config.max_object_bytes = 8u << 20;
  jitkit_target_info host;
  if (native) {
    if (jitkit_target_host(&host, error, capacity) != JITKIT_OK) {
      char teardown[128];
      (void)aigen_rel_lane_release(lane, teardown, sizeof teardown);
      return 0;
    }
    config.triple = host.triple;
    config.cpu = host.cpu;
    config.features = host.features;
  }
  int needs_jit = lane_plan_needs_jit(plan);
  if (!needs_jit) {
    lane->engine = NULL;
  } else {
  if (jitkit_create(&config, &lane->engine, error, capacity) != JITKIT_OK) {
    char teardown[128];
    (void)aigen_rel_lane_release(lane, teardown, sizeof teardown);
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
  }
  for (uint32_t node = 0; node < plan->node_count; ++node) {
    char name[48];
    void *entry = NULL;
    switch (plan->node[node].kind) {
    case AIGEN_REL_NODE_FILTER: {
      aigen_rel_host_filter *host_filter =
          calloc(1, sizeof(*host_filter));
      if (!host_filter) {
        lane_error(error, capacity, "rel lane: host filter allocation failed");
        goto fail;
      }
      if (aigen_rel_host_filter_compile(plan, node, host_filter)) {
        lane->host_filter[node] = host_filter;
        break;
      }
      free(host_filter);
      snprintf(name, sizeof name, "rel_filter_%u", node);
      if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
          JITKIT_OK)
        goto fail;
      lane->filter[node] = (aigen_rel_kernel_fn)entry;
      break;
    }
    case AIGEN_REL_NODE_PROJECT: {
      aigen_rel_host_project *host_project =
          calloc(1, sizeof(*host_project));
      if (!host_project) {
        lane_error(error, capacity, "rel lane: host project allocation failed");
        goto fail;
      }
      if (aigen_rel_host_project_compile(plan, node, host_project)) {
        lane->host_project[node] = host_project;
        break;
      }
      free(host_project);
      snprintf(name, sizeof name, "rel_project_%u", node);
      if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
          JITKIT_OK)
        goto fail;
      lane->project[node] = (aigen_rel_kernel_fn)entry;
      break;
    }
    case AIGEN_REL_NODE_JOIN:
      if (aigen_rel_join_host_only(plan, node) ||
          lane_join_2key_host_supported(plan, node))
        break;
      if (!aigen_rel_join_host_build(plan, node, 0)) {
        snprintf(name, sizeof name, "rel_join_build_%u", node);
        if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
            JITKIT_OK)
          goto fail;
        lane->join_build[node] = (aigen_rel_kernel_fn)entry;
      }
      snprintf(name, sizeof name, "rel_join_probe_%u", node);
      entry = NULL;
      lane_host_join *host_probe = calloc(1, sizeof(*host_probe));
      if (!host_probe) {
        lane_error(error, capacity, "rel lane: host join allocation failed");
        goto fail;
      }
      if (lane_host_join_compile(plan, node, host_probe))
        lane->host_probe[node] = host_probe;
      else
        free(host_probe);
      if (!lane->host_probe[node]) {
        if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
            JITKIT_OK)
          goto fail;
        lane->join_probe[node] = (aigen_rel_kernel_fn)entry;
      }
      if (aigen_rel_join_swap_emit(plan, node)) {
        if (!aigen_rel_join_host_build(plan, node, 1)) {
          snprintf(name, sizeof name, "rel_join_build_swap_%u", node);
          entry = NULL;
          if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
              JITKIT_OK)
            goto fail;
          lane->join_build_swap[node] = (aigen_rel_kernel_fn)entry;
        }
        snprintf(name, sizeof name, "rel_join_probe_swap_%u", node);
        entry = NULL;
        if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
            JITKIT_OK)
          goto fail;
        lane->join_probe_swap[node] = (aigen_rel_kernel_fn)entry;
      }
      break;
    case AIGEN_REL_NODE_GROUP:
      if (aigen_rel_group_host_only(plan, node))
        break;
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
  if (lane->engine) {
    for (uint32_t node = 0; node < plan->node_count; ++node) {
      if (plan->node[node].kind != AIGEN_REL_NODE_GROUP)
        continue;
      if (aigen_rel_flow_group_prepare(plan, node, lane->engine,
                                       &lane->flow_group, NULL, 0))
        break;
    }
    jitkit_target_read(lane->engine, &lane->target);
    jitkit_ledger_read(lane->engine, &lane->ledger);
  }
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
  if (lane->host_project[node_index]) {
    aigen_rel_host_project_apply(
        plan, (const aigen_rel_host_project *)lane->host_project[node_index],
        node_index, input->rows, (const void *const *)input->data,
        (const char *const *)input->base, input->selection,
        (void *const *)output->data, (const char *const *)output->base);
    output->rows = input->rows;
    return 1;
  }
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

typedef struct {
  uint32_t *slots;
  uint32_t *next;
  uint64_t capacity;
  size_t slots_bytes;
  size_t next_bytes;
  int slots_mapped;
  int next_mapped;
  uint64_t max_chain;
  uint64_t *filter;
  uint64_t filter_word_mask;
  size_t filter_bytes;
  int filter_mapped;
  int direct_mode;
  int64_t direct_min;
  int64_t direct_max;
} lane_join_hash;

static void lane_join_hash_free(lane_join_hash *hash) {
  if (!hash)
    return;
  aigen_rel_buffer_free(hash->slots, hash->slots_bytes, hash->slots_mapped);
  aigen_rel_buffer_free(hash->next, hash->next_bytes, hash->next_mapped);
  aigen_rel_buffer_free(hash->filter, hash->filter_bytes, hash->filter_mapped);
  memset(hash, 0, sizeof(*hash));
}

static inline uint64_t lane_join_hash_key(uint64_t key) {
  uint64_t hashed = 0xcbf29ce484222325ull ^ key;
  hashed *= 0x100000001b3ull;
  return hashed ^ (hashed >> 29);
}

/* Each build key sets two bits in one 64-bit word chosen by a mixed hash.
 * Probes reject only when either bit is clear, so keys in the table never
 * false-negative; the compact word bitmap avoids random slot loads and
 * unpredictable bucket branches on sparse host join probes. */
static inline void lane_join_filter_add(uint64_t *filter, uint64_t word_mask,
                                        uint64_t hash) {
  uint64_t mixed = hash * 0x9e3779b97f4a7c15ull;
  uint32_t b1 = (uint32_t)(mixed & 63u);
  uint32_t b2 = (uint32_t)((mixed >> 6) & 63u);
  filter[(mixed >> 32) & word_mask] |= (1ull << b1) | (1ull << b2);
}

static inline int lane_join_filter_test(const uint64_t *filter,
                                        uint64_t word_mask, uint64_t hash) {
  uint64_t mixed = hash * 0x9e3779b97f4a7c15ull;
  uint32_t b1 = (uint32_t)(mixed & 63u);
  uint32_t b2 = (uint32_t)((mixed >> 6) & 63u);
  uint64_t need = (1ull << b1) | (1ull << b2);
  return (filter[(mixed >> 32) & word_mask] & need) == need;
}

static int lane_join_hash_build_plan(aigen_rel_kernel_fn build_kernel,
                                     const aigen_rel_plan *plan,
                                     uint32_t node_index, int swap,
                                     const aigen_rel_table *build,
                                     uint64_t probe_rows, int want_filter,
                                     lane_join_hash *hash, char *error,
                                     size_t capacity) {
  memset(hash, 0, sizeof(*hash));
  if (build->rows >= UINT32_MAX || probe_rows >= UINT32_MAX) {
    lane_error(error, capacity,
               "rel lane: join row count exceeds i32 slot space");
    return 0;
  }
  hash->capacity =
      aigen_rel_policy_join_buckets(build->rows, probe_rows);
  hash->slots_bytes = (size_t)hash->capacity * sizeof(uint32_t);
  hash->next_bytes = (size_t)build->rows * sizeof(uint32_t);
  hash->slots =
      aigen_rel_buffer_calloc(hash->slots_bytes, &hash->slots_mapped);
  hash->next =
      aigen_rel_buffer_alloc(hash->next_bytes, &hash->next_mapped);
  if (!hash->slots || (build->rows && !hash->next)) {
    lane_join_hash_free(hash);
    lane_error(error, capacity, "rel lane: join scratch allocation failed");
    return 0;
  }
  /* Two bits per build key keep a 1 MiB-capped word bitmap low density on
   * sparse probes while staying smaller than the hash bucket array. */
  if (want_filter && build->rows >= 128u && probe_rows >= 262144u &&
      build->rows <= probe_rows / 8u) {
    uint64_t words = 1ull << 6;
    uint64_t want = build->rows / 2u;
    while (words < want && words < (1ull << 17))
      words <<= 1;
    hash->filter_word_mask = words - 1u;
    hash->filter_bytes = (size_t)(words * sizeof(uint64_t));
    hash->filter = aigen_rel_buffer_calloc(hash->filter_bytes,
                                           &hash->filter_mapped);
    if (!hash->filter) {
      lane_join_hash_free(hash);
      lane_error(error, capacity, "rel lane: join filter allocation failed");
      return 0;
    }
  }
  const aigen_rel_node *node = &plan->node[node_index];
  uint32_t build_node = swap ? node->u.join.left : node->u.join.right;
  uint32_t key_expr = swap ? node->u.join.left_key[0]
                           : node->u.join.right_key[0];
  uint32_t key_column = plan->expr[key_expr].column;
  aigen_rel_type key_type = plan->node[build_node].out_types[key_column];
  int key_wide =
      key_type != AIGEN_REL_TYPE_I32 && key_type != AIGEN_REL_TYPE_DATE;
  const void *key_data = build->data[key_column];
  const uint64_t *build_selection = build->selection;
  if (hash->filter && !key_data) {
    lane_join_hash_free(hash);
    lane_error(error, capacity, "rel lane: join key missing");
    return 0;
  }
  if (build_kernel) {
    aigen_rel_io io;
    memset(&io, 0, sizeof(io));
    io.build_rows = build->rows;
    io.build_sel = build->selection;
    for (uint32_t c = 0; c < build->column_count; ++c) {
      io.build_col[c] = build->data[c];
      io.build_base[c] = build->base[c];
    }
    io.hash_slots = hash->slots;
    io.build_next = hash->next;
    io.hash_mask = hash->capacity - 1u;
    build_kernel(&io);
    if (hash->filter) {
      for (uint64_t row = 0; row < build->rows; ++row) {
        uint64_t physical = build_selection ? build_selection[row] : row;
        uint64_t key =
            key_wide ? (uint64_t)((const int64_t *)key_data)[physical]
                     : (uint64_t)(int64_t)((const int32_t *)key_data)[physical];
        lane_join_filter_add(hash->filter, hash->filter_word_mask,
                             lane_join_hash_key(key));
      }
    }
  } else {
    if (!key_data) {
      lane_join_hash_free(hash);
      lane_error(error, capacity, "rel lane: join build key missing");
      return 0;
    }
    uint64_t mask = hash->capacity - 1u;
    for (uint64_t row = 0; row < build->rows; ++row) {
      uint64_t physical = build_selection ? build_selection[row] : row;
      uint64_t key =
          key_wide ? (uint64_t)((const int64_t *)key_data)[physical]
                   : (uint64_t)(int64_t)((const int32_t *)key_data)[physical];
      uint64_t hashed = lane_join_hash_key(key);
      uint64_t slot = hashed & mask;
      hash->next[row] = hash->slots[slot];
      hash->slots[slot] = (uint32_t)(row + 1u);
      if (hash->filter)
        lane_join_filter_add(hash->filter, hash->filter_word_mask, hashed);
    }
  }
  for (uint64_t slot = 0; slot < hash->capacity; ++slot) {
    uint64_t length = 0;
    uint32_t index = hash->slots[slot];
    while (index != 0) {
      length++;
      index = hash->next[index - 1u];
    }
    if (length > hash->max_chain)
      hash->max_chain = length;
  }
  return 1;
}

static int lane_join_hash_build(aigen_rel_lane *lane,
                                const aigen_rel_plan *plan,
                                uint32_t node_index,
                                const aigen_rel_table *right,
                                uint64_t probe_rows, lane_join_hash *hash,
                                char *error, size_t capacity) {
  aigen_rel_kernel_fn build_kernel =
      aigen_rel_join_host_build(plan, node_index, 0)
          ? NULL
          : lane->join_build[node_index];
  return lane_join_hash_build_plan(
      build_kernel, plan, node_index, 0, right, probe_rows,
      lane->host_probe[node_index] != NULL, hash, error, capacity);
}

static int lane_join_key_supported(aigen_rel_type type) {
  return type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_I64 ||
         type == AIGEN_REL_TYPE_DATE || type == AIGEN_REL_TYPE_DEC2 ||
         type == AIGEN_REL_TYPE_DEC4 || type == AIGEN_REL_TYPE_DEC6;
}

static int64_t lane_join_key_value(const aigen_rel_table *table, uint32_t column,
                                   uint64_t logical_row) {
  uint64_t physical =
      table->selection ? table->selection[logical_row] : logical_row;
  if (table->types[column] == AIGEN_REL_TYPE_I32 ||
      table->types[column] == AIGEN_REL_TYPE_DATE)
    return ((const int32_t *)table->data[column])[physical];
  return ((const int64_t *)table->data[column])[physical];
}

static inline void lane_copy_cell_inline(aigen_rel_type type,
                                        const void *source, uint64_t source_row,
                                        void *target, uint64_t target_row) {
  switch (type) {
  case AIGEN_REL_TYPE_I32:
  case AIGEN_REL_TYPE_DATE:
    ((int32_t *)target)[target_row] = ((const int32_t *)source)[source_row];
    break;
  case AIGEN_REL_TYPE_I64:
  case AIGEN_REL_TYPE_DEC2:
  case AIGEN_REL_TYPE_DEC4:
  case AIGEN_REL_TYPE_DEC6:
    ((int64_t *)target)[target_row] = ((const int64_t *)source)[source_row];
    break;
  case AIGEN_REL_TYPE_F64:
    ((double *)target)[target_row] = ((const double *)source)[source_row];
    break;
  case AIGEN_REL_TYPE_STR:
    ((aigen_raw_slice *)target)[target_row] =
        ((const aigen_raw_slice *)source)[source_row];
    break;
  }
}

static void lane_join_zero_cell(aigen_rel_type type, void *data,
                                uint64_t row) {
  size_t width = aigen_rel_type_width(type);
  memset((char *)data + (size_t)row * width, 0, width);
}

static void lane_join_copy_matched(const aigen_rel_node *node,
                                   const aigen_rel_table *left,
                                   const aigen_rel_table *right,
                                   uint64_t left_logical,
                                   uint64_t right_logical,
                                   aigen_rel_table *output, uint64_t out_row) {
  for (uint32_t c = 0; c < node->out_count; ++c) {
    uint8_t side = node->u.join.out_side[c];
    uint32_t source_col = node->u.join.out_column[c];
    const aigen_rel_table *source = side ? right : left;
    uint64_t logical = side ? right_logical : left_logical;
    uint64_t physical =
        source->selection ? source->selection[logical] : logical;
    lane_copy_cell_inline(node->out_types[c], source->data[source_col], physical,
                        output->data[c], out_row);
  }
}

static void lane_join_copy_left(const aigen_rel_node *node,
                                const aigen_rel_table *left,
                                uint64_t left_logical, aigen_rel_table *output,
                                uint64_t out_row) {
  uint64_t physical =
      left->selection ? left->selection[left_logical] : left_logical;
  for (uint32_t c = 0; c < node->out_count; ++c)
    lane_copy_cell_inline(node->out_types[c], left->data[c], physical,
                          output->data[c], out_row);
}

static void lane_join_copy_left_unmatched(const aigen_rel_node *node,
                                          const aigen_rel_table *left,
                                          const aigen_rel_table *right,
                                          uint64_t left_logical,
                                          aigen_rel_table *output,
                                          uint64_t out_row) {
  uint64_t left_physical =
      left->selection ? left->selection[left_logical] : left_logical;
  for (uint32_t c = 0; c < node->out_count; ++c) {
    uint8_t side = node->u.join.out_side[c];
    uint32_t source_col = node->u.join.out_column[c];
    if (side == 0) {
      (void)right;
      lane_copy_cell_inline(node->out_types[c], left->data[source_col],
                            left_physical, output->data[c], out_row);
    } else {
      lane_join_zero_cell(node->out_types[c], output->data[c], out_row);
    }
  }
}

typedef struct {
  uint32_t key_count;
  const void *left_data[2];
  const void *right_data[2];
  uint8_t left_wide[2];
  uint8_t right_wide[2];
} lane_join_prefilter_keys;

static uint8_t lane_join_prefilter_wide(aigen_rel_type type) {
  return (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE) ? 0u : 1u;
}

static inline uint64_t lane_join_prefilter_value(const void *data, uint8_t wide,
                                                 uint64_t physical) {
  if (!wide)
    return (uint64_t)(int64_t)((const int32_t *)data)[physical];
  return (uint64_t)((const int64_t *)data)[physical];
}

static inline uint64_t lane_join_prefilter_hash_keys(
    const lane_join_prefilter_keys *keys, int use_right, uint64_t physical) {
  const void *const *data = use_right ? keys->right_data : keys->left_data;
  const uint8_t *wide = use_right ? keys->right_wide : keys->left_wide;
  uint64_t hash = 0xcbf29ce484222325ull;
  hash ^= lane_join_prefilter_value(data[0], wide[0], physical);
  hash *= 0x100000001b3ull;
  hash ^= hash >> 29;
  if (keys->key_count > 1u) {
    hash ^= lane_join_prefilter_value(data[1], wide[1], physical);
    hash *= 0x100000001b3ull;
    hash ^= hash >> 29;
  }
  return hash;
}

static int lane_join_prefilter_keys_prepare(
    const aigen_rel_plan *plan, const aigen_rel_node *node,
    const aigen_rel_table *left, const aigen_rel_table *right,
    lane_join_prefilter_keys *out) {
  if (node->u.join.key_count > 2u)
    return 0;
  memset(out, 0, sizeof(*out));
  out->key_count = node->u.join.key_count;
  for (uint32_t k = 0; k < node->u.join.key_count; ++k) {
    const aigen_rel_expr *left_expr =
        &plan->expr[node->u.join.left_key[k]];
    const aigen_rel_expr *right_expr =
        &plan->expr[node->u.join.right_key[k]];
    uint32_t left_column = left_expr->column;
    uint32_t right_column = right_expr->column;
    if (left_expr->kind != AIGEN_REL_EXPR_COLUMN ||
        right_expr->kind != AIGEN_REL_EXPR_COLUMN ||
        left_column >= left->column_count ||
        right_column >= right->column_count ||
        left->types[left_column] != right->types[right_column] ||
        !left->data[left_column] || !right->data[right_column])
      return 0;
    out->left_wide[k] = lane_join_prefilter_wide(left->types[left_column]);
    out->right_wide[k] = out->left_wide[k];
    out->left_data[k] = left->data[left_column];
    out->right_data[k] = right->data[right_column];
  }
  return 1;
}

static int lane_join_prefilter_build(const aigen_rel_plan *plan,
                                     const aigen_rel_node *node,
                                     const aigen_rel_table *left,
                                     const aigen_rel_table *right,
                                     aigen_rel_table *compact, int *used,
                                     char *error, size_t capacity) {
  *used = 0;
  if (node->u.join.kind != AIGEN_REL_JOIN_INNER ||
      right->rows >= UINT32_MAX ||
      !aigen_rel_policy_join_prefilter_admit(left->rows, right->rows))
    return 1;
  /* Numeric column keys are validated and bounded by join finalization. */
  lane_join_prefilter_keys keys;
  if (!lane_join_prefilter_keys_prepare(plan, node, left, right, &keys))
    return 1;
  uint64_t words = 64u;
  uint64_t want = left->rows / 2u;
  while (words < want && words < AIGEN_REL_JOIN_PREFILTER_MAX_WORDS)
    words <<= 1;
  size_t filter_bytes = (size_t)words * sizeof(uint64_t);
  int filter_mapped = 0;
  uint64_t *filter = aigen_rel_buffer_calloc(filter_bytes, &filter_mapped);
  if (!filter) {
    lane_error(error, capacity,
               "rel lane: join prefilter allocation failed");
    return 0;
  }
  uint64_t word_mask = words - 1u;
  for (uint64_t row = 0; row < left->rows; ++row) {
    uint64_t physical = left->selection ? left->selection[row] : row;
    uint64_t hash =
        lane_join_prefilter_hash_keys(&keys, 0, physical);
    lane_join_filter_add(filter, word_mask, hash);
  }
  uint64_t kept = 0;
  for (uint64_t row = 0; row < right->rows; ++row) {
    uint64_t physical = right->selection ? right->selection[row] : row;
    uint64_t hash =
        lane_join_prefilter_hash_keys(&keys, 1, physical);
    if (lane_join_filter_test(filter, word_mask, hash))
      kept++;
  }
  if (kept == 0 || kept > right->rows - right->rows / 4u) {
    aigen_rel_buffer_free(filter, filter_bytes, filter_mapped);
    return 1;
  }
  if (!aigen_rel_table_alloc(compact, right->types, right->column_count, kept,
                             right->base, error, capacity)) {
    aigen_rel_buffer_free(filter, filter_bytes, filter_mapped);
    return 0;
  }
  if (plan->node[node->u.join.right].kind == AIGEN_REL_NODE_FILTER) {
    size_t selection_bytes = (size_t)kept * sizeof(uint64_t);
    int selection_mapped = 0;
    uint64_t *identity =
        aigen_rel_buffer_alloc(selection_bytes, &selection_mapped);
    if (!identity) {
      aigen_rel_table_release(compact, right->column_count);
      aigen_rel_buffer_free(filter, filter_bytes, filter_mapped);
      lane_error(error, capacity,
                 "rel lane: join prefilter selection allocation failed");
      return 0;
    }
    for (uint64_t row = 0; row < kept; ++row)
      identity[row] = row;
    compact->selection = identity;
    compact->selection_capacity = kept;
    compact->selection_mapped = (uint8_t)selection_mapped;
  }
  uint64_t out_row = 0;
  for (uint64_t row = 0; row < right->rows; ++row) {
    uint64_t physical = right->selection ? right->selection[row] : row;
    uint64_t hash =
        lane_join_prefilter_hash_keys(&keys, 1, physical);
    if (!lane_join_filter_test(filter, word_mask, hash))
      continue;
    for (uint32_t c = 0; c < right->column_count; ++c)
      if (right->data[c])
        lane_copy_cell_inline(right->types[c], right->data[c], physical,
                              compact->data[c], out_row);
    out_row++;
  }
  aigen_rel_buffer_free(filter, filter_bytes, filter_mapped);
  compact->rows = out_row;
  *used = 1;
  return 1;
}

static int lane_host_join_key_type(aigen_rel_type type, uint32_t *wide) {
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

static int lane_host_join_compile(const aigen_rel_plan *plan,
                                  uint32_t node_index,
                                  lane_host_join *out) {
  if (!plan || node_index >= plan->node_count ||
      node_index >= AIGEN_REL_MAX_NODES || !out)
    return 0;
  const aigen_rel_node *node = &plan->node[node_index];
  if (node->kind != AIGEN_REL_NODE_JOIN || node->u.join.key_count != 1 ||
      node->u.join.left >= plan->node_count ||
      node->u.join.right >= plan->node_count ||
      node->u.join.left_key[0] >= plan->expr_count ||
      node->u.join.right_key[0] >= plan->expr_count)
    return 0;
  const aigen_rel_expr *left_key = &plan->expr[node->u.join.left_key[0]];
  const aigen_rel_expr *right_key = &plan->expr[node->u.join.right_key[0]];
  const aigen_rel_node *left = &plan->node[node->u.join.left];
  const aigen_rel_node *right = &plan->node[node->u.join.right];
  if (left_key->kind != AIGEN_REL_EXPR_COLUMN ||
      right_key->kind != AIGEN_REL_EXPR_COLUMN ||
      left_key->column >= left->out_count ||
      right_key->column >= right->out_count ||
      left->out_types[left_key->column] !=
          right->out_types[right_key->column])
    return 0;
  uint32_t wide = 0;
  if (!lane_host_join_key_type(left->out_types[left_key->column], &wide))
    return 0;
  memset(out, 0, sizeof(*out));
  out->kind = node->u.join.kind;
  out->wide = wide;
  out->left_key_column = left_key->column;
  out->right_key_column = right_key->column;
  if (node->u.join.kind == AIGEN_REL_JOIN_INNER ||
      node->u.join.kind == AIGEN_REL_JOIN_LEFT) {
    out->out_count = node->out_count;
    if (node->out_count > AIGEN_REL_MAX_COLUMNS)
      return 0;
    for (uint32_t c = 0; c < node->out_count; ++c) {
      uint8_t side = node->u.join.out_side[c];
      uint32_t source = node->u.join.out_column[c];
      const aigen_rel_node *schema = side == 0 ? left : right;
      if (source >= schema->out_count)
        return 0;
      lane_host_copy_group *group;
      if (side == 0)
        group = aigen_rel_type_width(schema->out_types[source]) == 4
                    ? &out->left4
                    : &out->left8;
      else
        group = aigen_rel_type_width(schema->out_types[source]) == 4
                    ? &out->right4
                    : &out->right8;
      if (group->count >= AIGEN_REL_MAX_COLUMNS)
        return 0;
      group->source[group->count] = source;
      group->out_index[group->count] = c;
      group->count++;
    }
    return 1;
  }
  if (node->u.join.kind != AIGEN_REL_JOIN_SEMI &&
      node->u.join.kind != AIGEN_REL_JOIN_ANTI)
    return 0;
  out->out_count = left->out_count;
  if (left->out_count == 0 || left->out_count > AIGEN_REL_MAX_COLUMNS)
    return 0;
  for (uint32_t c = 0; c < left->out_count; ++c) {
    lane_host_copy_group *group =
        aigen_rel_type_width(left->out_types[c]) == 4 ? &out->left4
                                                      : &out->left8;
    if (group->count >= AIGEN_REL_MAX_COLUMNS)
      return 0;
    group->source[group->count] = c;
    group->out_index[group->count] = c;
    group->count++;
  }
  return 1;
}

int aigen_rel_join_host_probe_supported(const aigen_rel_plan *plan,
                                         uint32_t node_index) {
  lane_host_join probe;
  return lane_host_join_compile(plan, node_index, &probe);
}

static inline void lane_host_join_copy_lists(
    const lane_host_copy_group *left4, const lane_host_copy_group *left8,
    const lane_host_copy_group *right4, const lane_host_copy_group *right8,
    const void *const *left4_src, const void *const *left8_src,
    const void *const *right4_src, const void *const *right8_src,
    void *const *outputs, uint64_t probe, uint64_t build, uint64_t out_row) {
  for (uint32_t i = 0; i < left4->count; ++i)
    ((int32_t *)outputs[left4->out_index[i]])[out_row] =
        ((const int32_t *)left4_src[i])[probe];
  for (uint32_t i = 0; i < left8->count; ++i) {
    uint64_t value;
    memcpy(&value, (const char *)left8_src[i] + probe * 8u, 8u);
    memcpy((char *)outputs[left8->out_index[i]] + out_row * 8u, &value, 8u);
  }
  for (uint32_t i = 0; i < right4->count; ++i)
    ((int32_t *)outputs[right4->out_index[i]])[out_row] =
        ((const int32_t *)right4_src[i])[build];
  for (uint32_t i = 0; i < right8->count; ++i) {
    uint64_t value;
    memcpy(&value, (const char *)right8_src[i] + build * 8u, 8u);
    memcpy((char *)outputs[right8->out_index[i]] + out_row * 8u, &value,
           8u);
  }
}

static void lane_host_join_apply(const lane_host_join *join, aigen_rel_io *io) {
  if (join->out_count == 0 || io->in_rows == 0)
    return;
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  const uint32_t *slots = io->hash_slots;
  const uint32_t *next = io->build_next;
  const uint64_t mask = io->hash_mask;
  const void *left4_src[AIGEN_REL_MAX_COLUMNS];
  const void *left8_src[AIGEN_REL_MAX_COLUMNS];
  const void *right4_src[AIGEN_REL_MAX_COLUMNS];
  const void *right8_src[AIGEN_REL_MAX_COLUMNS];
  void *outputs[AIGEN_REL_MAX_COLUMNS];
  for (uint32_t i = 0; i < join->left4.count; ++i)
    left4_src[i] = io->in_col[join->left4.source[i]];
  for (uint32_t i = 0; i < join->left8.count; ++i)
    left8_src[i] = io->in_col[join->left8.source[i]];
  for (uint32_t i = 0; i < join->right4.count; ++i)
    right4_src[i] = io->build_col[join->right4.source[i]];
  for (uint32_t i = 0; i < join->right8.count; ++i)
    right8_src[i] = io->build_col[join->right8.source[i]];
  for (uint32_t i = 0; i < join->out_count; ++i)
    outputs[i] = io->out_col[i];
  uint64_t out_row = io->out_rows;

  const uint64_t *join_filter = io->join_filter;
  const uint64_t join_filter_word_mask = io->join_filter_word_mask;
#define LANE_HOST_JOIN_PROBE_LOOP(KEY_TYPE, LOAD_PROBE, FILTERED)              \
  do {                                                                         \
    const KEY_TYPE *left =                                                     \
        (const KEY_TYPE *)io->in_col[join->left_key_column];                  \
    const KEY_TYPE *right =                                                    \
        (const KEY_TYPE *)io->build_col[join->right_key_column];              \
    while (row < io->in_rows) {                                                \
      uint64_t probe = (LOAD_PROBE);                                           \
      int64_t key = (int64_t)left[probe];                                      \
      uint64_t hash = 0xcbf29ce484222325ull ^ (uint64_t)key;                   \
      hash *= 0x100000001b3ull;                                                \
      hash ^= hash >> 29;                                                      \
      if (FILTERED) {                                                          \
        uint64_t mixed = hash * 0x9e3779b97f4a7c15ull;                         \
        uint64_t w = join_filter[(mixed >> 32) & join_filter_word_mask];       \
        uint64_t need = (1ull << (mixed & 63u)) |                              \
                        (1ull << ((mixed >> 6) & 63u));                        \
        if ((w & need) != need) {                                              \
          row++;                                                               \
          continue;                                                            \
        }                                                                      \
      }                                                                        \
      uint32_t entry = slots[hash & mask];                                     \
      while (entry != 0) {                                                     \
        uint64_t build_row = (uint64_t)entry - 1u;                             \
        uint64_t build = build_sel ? build_sel[build_row] : build_row;         \
        if ((int64_t)right[build] == key) {                                    \
          lane_host_join_copy_lists(                                           \
              &join->left4, &join->left8, &join->right4, &join->right8,        \
              left4_src, left8_src, right4_src, right8_src, outputs, probe,    \
              build, out_row);                                                 \
          out_row++;                                                           \
        }                                                                      \
        entry = next[build_row];                                               \
      }                                                                        \
      row++;                                                                   \
    }                                                                          \
  } while (0)

#define LANE_HOST_JOIN_PROBE_ALL(FILTERED)                                    \
  do {                                                                         \
    if (!join->wide) {                                                         \
      uint64_t row = 0;                                                        \
      if (in_sel)                                                              \
        LANE_HOST_JOIN_PROBE_LOOP(int32_t, in_sel[row], FILTERED);             \
      else                                                                     \
        LANE_HOST_JOIN_PROBE_LOOP(int32_t, row, FILTERED);                     \
    } else {                                                                   \
      uint64_t row = 0;                                                        \
      if (in_sel)                                                              \
        LANE_HOST_JOIN_PROBE_LOOP(int64_t, in_sel[row], FILTERED);             \
      else                                                                     \
        LANE_HOST_JOIN_PROBE_LOOP(int64_t, row, FILTERED);                     \
    }                                                                          \
  } while (0)

  if (join_filter)
    LANE_HOST_JOIN_PROBE_ALL(1);
  else
    LANE_HOST_JOIN_PROBE_ALL(0);
#undef LANE_HOST_JOIN_PROBE_ALL
#undef LANE_HOST_JOIN_PROBE_LOOP
  io->out_rows = out_row;
}

static void lane_host_join_copy_zero_lists(
    const lane_host_copy_group *right4, const lane_host_copy_group *right8,
    void *const *outputs, uint64_t out_row) {
  for (uint32_t i = 0; i < right4->count; ++i)
    ((int32_t *)outputs[right4->out_index[i]])[out_row] = 0;
  for (uint32_t i = 0; i < right8->count; ++i) {
    uint64_t zero = 0;
    memcpy((char *)outputs[right8->out_index[i]] + out_row * 8u, &zero, 8u);
  }
}

static void lane_host_join_apply_left(const lane_host_join *join,
                                      aigen_rel_io *io) {
  if (join->out_count == 0 || io->in_rows == 0)
    return;
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  const uint32_t *slots = io->hash_slots;
  const uint32_t *next = io->build_next;
  const uint64_t mask = io->hash_mask;
  const void *left4_src[AIGEN_REL_MAX_COLUMNS];
  const void *left8_src[AIGEN_REL_MAX_COLUMNS];
  const void *right4_src[AIGEN_REL_MAX_COLUMNS];
  const void *right8_src[AIGEN_REL_MAX_COLUMNS];
  void *outputs[AIGEN_REL_MAX_COLUMNS];
  for (uint32_t i = 0; i < join->left4.count; ++i)
    left4_src[i] = io->in_col[join->left4.source[i]];
  for (uint32_t i = 0; i < join->left8.count; ++i)
    left8_src[i] = io->in_col[join->left8.source[i]];
  for (uint32_t i = 0; i < join->right4.count; ++i)
    right4_src[i] = io->build_col[join->right4.source[i]];
  for (uint32_t i = 0; i < join->right8.count; ++i)
    right8_src[i] = io->build_col[join->right8.source[i]];
  for (uint32_t i = 0; i < join->out_count; ++i)
    outputs[i] = io->out_col[i];
  uint64_t out_row = io->out_rows;
#define LANE_HOST_LEFT_PROBE_LOOP(KEY_TYPE, LOAD_PROBE)                       \
  do {                                                                         \
    const KEY_TYPE *left =                                                     \
        (const KEY_TYPE *)io->in_col[join->left_key_column];                  \
    const KEY_TYPE *right =                                                    \
        (const KEY_TYPE *)io->build_col[join->right_key_column];              \
    while (row < io->in_rows) {                                                \
      uint64_t probe = (LOAD_PROBE);                                           \
      int64_t key = (int64_t)left[probe];                                      \
      uint64_t hash = 0xcbf29ce484222325ull ^ (uint64_t)key;                   \
      hash *= 0x100000001b3ull;                                                \
      hash ^= hash >> 29;                                                      \
      uint32_t entry = slots[hash & mask];                                     \
      int matched = 0;                                                         \
      while (entry != 0) {                                                     \
        uint64_t build_row = (uint64_t)entry - 1u;                             \
        uint64_t build = build_sel ? build_sel[build_row] : build_row;         \
        if ((int64_t)right[build] == key) {                                    \
          lane_host_join_copy_lists(                                           \
              &join->left4, &join->left8, &join->right4, &join->right8,        \
              left4_src, left8_src, right4_src, right8_src, outputs, probe,    \
              build, out_row);                                                 \
          out_row++;                                                           \
          matched = 1;                                                         \
        }                                                                      \
        entry = next[build_row];                                               \
      }                                                                        \
      if (!matched) {                                                          \
        lane_host_join_copy_lists(                                             \
            &join->left4, &join->left8, &join->right4, &join->right8,          \
            left4_src, left8_src, right4_src, right8_src, outputs, probe,      \
            0, out_row);                                                       \
        lane_host_join_copy_zero_lists(&join->right4, &join->right8, outputs,  \
                                       out_row);                               \
        out_row++;                                                             \
      }                                                                        \
      row++;                                                                   \
    }                                                                          \
  } while (0)
  if (!join->wide) {
    uint64_t row = 0;
    if (in_sel)
      LANE_HOST_LEFT_PROBE_LOOP(int32_t, in_sel[row]);
    else
      LANE_HOST_LEFT_PROBE_LOOP(int32_t, row);
  } else {
    uint64_t row = 0;
    if (in_sel)
      LANE_HOST_LEFT_PROBE_LOOP(int64_t, in_sel[row]);
    else
      LANE_HOST_LEFT_PROBE_LOOP(int64_t, row);
  }
#undef LANE_HOST_LEFT_PROBE_LOOP
  io->out_rows = out_row;
}

static void lane_host_join_apply_direct(
    const lane_host_join *join, aigen_rel_io *io, const uint16_t *heads,
    const uint16_t *next, int64_t min_value, int64_t max_value) {
  if (!join || join->kind != AIGEN_REL_JOIN_INNER || join->out_count == 0 ||
      io->in_rows == 0 || !heads || !next)
    return;
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  const void *left4_src[AIGEN_REL_MAX_COLUMNS];
  const void *left8_src[AIGEN_REL_MAX_COLUMNS];
  const void *right4_src[AIGEN_REL_MAX_COLUMNS];
  const void *right8_src[AIGEN_REL_MAX_COLUMNS];
  void *outputs[AIGEN_REL_MAX_COLUMNS];
  for (uint32_t i = 0; i < join->left4.count; ++i)
    left4_src[i] = io->in_col[join->left4.source[i]];
  for (uint32_t i = 0; i < join->left8.count; ++i)
    left8_src[i] = io->in_col[join->left8.source[i]];
  for (uint32_t i = 0; i < join->right4.count; ++i)
    right4_src[i] = io->build_col[join->right4.source[i]];
  for (uint32_t i = 0; i < join->right8.count; ++i)
    right8_src[i] = io->build_col[join->right8.source[i]];
  for (uint32_t i = 0; i < join->out_count; ++i)
    outputs[i] = io->out_col[i];
  uint64_t out_row = io->out_rows;
#define LANE_DIRECT_PROBE_LOOP(KEY_TYPE, LOAD_PROBE)                           \
  do {                                                                         \
    const KEY_TYPE *left =                                                     \
        (const KEY_TYPE *)io->in_col[join->left_key_column];                  \
    uint64_t row = 0;                                                          \
    while (row < io->in_rows) {                                                \
      uint64_t probe = (LOAD_PROBE);                                           \
      int64_t key = (int64_t)left[probe];                                      \
      if (key >= min_value && key <= max_value) {                              \
        uint32_t entry = (uint32_t)heads[(uint64_t)key - (uint64_t)min_value];  \
        while (entry != 0) {                                                   \
          uint64_t build_row = (uint64_t)entry - 1u;                           \
          uint64_t build = build_sel ? build_sel[build_row] : build_row;       \
          lane_host_join_copy_lists(                                           \
              &join->left4, &join->left8, &join->right4, &join->right8,        \
              left4_src, left8_src, right4_src, right8_src, outputs, probe,    \
              build, out_row);                                                 \
          out_row++;                                                           \
          entry = next[build_row];                                             \
        }                                                                      \
      }                                                                        \
      row++;                                                                   \
    }                                                                          \
  } while (0)
  if (!join->wide) {
    if (in_sel)
      LANE_DIRECT_PROBE_LOOP(int32_t, in_sel[row]);
    else
      LANE_DIRECT_PROBE_LOOP(int32_t, row);
  } else {
    if (in_sel)
      LANE_DIRECT_PROBE_LOOP(int64_t, in_sel[row]);
    else
      LANE_DIRECT_PROBE_LOOP(int64_t, row);
  }
#undef LANE_DIRECT_PROBE_LOOP
  io->out_rows = out_row;
}

static int lane_host_join_apply_merge_left4(
    const lane_host_join *join, aigen_rel_io *io, uint64_t *right_pos_io,
    int *have_last_io, int64_t *last_key_io) {
  if (!join || io->in_rows == 0)
    return 1;
  const void *build_key_data = io->build_col[join->right_key_column];
  if (!build_key_data)
    return 0;
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  const int32_t *source0 = io->in_col[join->left4.source[0]];
  const int32_t *source1 = io->in_col[join->left4.source[1]];
  const int32_t *source2 = io->in_col[join->left4.source[2]];
  const int32_t *source3 = io->in_col[join->left4.source[3]];
  int32_t *output0 = io->out_col[join->left4.out_index[0]];
  int32_t *output1 = io->out_col[join->left4.out_index[1]];
  int32_t *output2 = io->out_col[join->left4.out_index[2]];
  int32_t *output3 = io->out_col[join->left4.out_index[3]];
  uint64_t out_row = io->out_rows;
  uint64_t right_pos = *right_pos_io;
  int have_last = *have_last_io;
  int64_t last_key = *last_key_io;
  const uint64_t build_rows = io->build_rows;
  const int32_t *left = (const int32_t *)io->in_col[join->left_key_column];
  const int32_t *right_keys = (const int32_t *)build_key_data;
  uint64_t cached_build = 0;
  int64_t cached_rkey = 0;
  int have_right = 0;
  uint64_t row = 0;
  while (row < io->in_rows) {
    uint64_t probe = in_sel ? in_sel[row] : row;
    int64_t key = (int64_t)left[probe];
    if (have_last && key < last_key) {
      *right_pos_io = right_pos;
      *have_last_io = have_last;
      *last_key_io = last_key;
      io->out_rows = out_row;
      return 0;
    }
    last_key = key;
    have_last = 1;
    while (right_pos < build_rows) {
      if (!have_right) {
        cached_build = build_sel ? build_sel[right_pos] : right_pos;
        cached_rkey = (int64_t)right_keys[cached_build];
        have_right = 1;
      }
      if (cached_rkey < key) {
        right_pos++;
        have_right = 0;
        continue;
      }
      break;
    }
    if (right_pos < build_rows) {
      int matched = cached_rkey == key;
      int32_t value0 = source0[probe];
      int32_t value1 = source1[probe];
      int32_t value2 = source2[probe];
      int32_t value3 = source3[probe];
      output0[out_row] = value0;
      output1[out_row] = value1;
      output2[out_row] = value2;
      output3[out_row] = value3;
      out_row += (uint64_t)matched;
    }
    row++;
  }
  *right_pos_io = right_pos;
  *have_last_io = have_last;
  *last_key_io = last_key;
  io->out_rows = out_row;
  return 1;
}

static int lane_host_join_apply_merge_left3_mixed(
    const lane_host_join *join, aigen_rel_io *io, uint64_t *right_pos_io,
    int *have_last_io, int64_t *last_key_io) {
  if (!join || io->in_rows == 0)
    return 1;
  const void *build_key_data = io->build_col[join->right_key_column];
  if (!build_key_data)
    return 0;
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  const int32_t *left4_a = io->in_col[join->left4.source[0]];
  const int32_t *left4_b = io->in_col[join->left4.source[1]];
  const char *left8 = io->in_col[join->left8.source[0]];
  int32_t *out4_a = io->out_col[join->left4.out_index[0]];
  int32_t *out4_b = io->out_col[join->left4.out_index[1]];
  char *out8 = io->out_col[join->left8.out_index[0]];
  uint64_t out_row = io->out_rows;
  uint64_t right_pos = *right_pos_io;
  int have_last = *have_last_io;
  int64_t last_key = *last_key_io;
  const uint64_t build_rows = io->build_rows;
  const int32_t *left =
      (const int32_t *)io->in_col[join->left_key_column];
  const int32_t *right_keys = (const int32_t *)build_key_data;
  uint64_t cached_build = 0;
  int64_t cached_rkey = 0;
  int have_right = 0;
  uint64_t row = 0;
  while (row < io->in_rows) {
    uint64_t probe = in_sel ? in_sel[row] : row;
    int64_t key = (int64_t)left[probe];
    if (have_last && key < last_key) {
      *right_pos_io = right_pos;
      *have_last_io = have_last;
      *last_key_io = last_key;
      io->out_rows = out_row;
      return 0;
    }
    last_key = key;
    have_last = 1;
    while (right_pos < build_rows) {
      if (!have_right) {
        cached_build = build_sel ? build_sel[right_pos] : right_pos;
        cached_rkey = (int64_t)right_keys[cached_build];
        have_right = 1;
      }
      if (cached_rkey < key) {
        right_pos++;
        have_right = 0;
        continue;
      }
      break;
    }
    if (right_pos < build_rows) {
      int matched = cached_rkey == key;
      uint64_t value8 = 0;
      memcpy(&value8, left8 + probe * 8u, 8u);
      out4_a[out_row] = left4_a[probe];
      out4_b[out_row] = left4_b[probe];
      memcpy(out8 + out_row * 8u, &value8, 8u);
      out_row += (uint64_t)matched;
    }
    row++;
  }
  *right_pos_io = right_pos;
  *have_last_io = have_last;
  *last_key_io = last_key;
  io->out_rows = out_row;
  return 1;
}

static int lane_host_join_apply_merge_left_mixed5(
    const lane_host_join *join, aigen_rel_io *io, uint64_t *right_pos_io,
    int *have_last_io, int64_t *last_key_io) {
  if (!join || io->in_rows == 0)
    return 1;
  const void *build_key_data = io->build_col[join->right_key_column];
  if (!build_key_data)
    return 0;
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  const int32_t *left4_a = io->in_col[join->left4.source[0]];
  const int32_t *left4_b = io->in_col[join->left4.source[1]];
  const char *left8_a = io->in_col[join->left8.source[0]];
  const char *left8_b = io->in_col[join->left8.source[1]];
  const int32_t *right4 = io->build_col[join->right4.source[0]];
  int32_t *out4_a = io->out_col[join->left4.out_index[0]];
  int32_t *out4_b = io->out_col[join->left4.out_index[1]];
  char *out8_a = io->out_col[join->left8.out_index[0]];
  char *out8_b = io->out_col[join->left8.out_index[1]];
  int32_t *out_right4 = io->out_col[join->right4.out_index[0]];
  uint64_t out_row = io->out_rows;
  uint64_t right_pos = *right_pos_io;
  int have_last = *have_last_io;
  int64_t last_key = *last_key_io;
  const uint64_t build_rows = io->build_rows;
  const int32_t *left =
      (const int32_t *)io->in_col[join->left_key_column];
  const int32_t *right_keys = (const int32_t *)build_key_data;
  uint64_t cached_build = 0;
  int64_t cached_rkey = 0;
  int have_right = 0;
  uint64_t row = 0;
  while (row < io->in_rows) {
    uint64_t probe = in_sel ? in_sel[row] : row;
    int64_t key = (int64_t)left[probe];
    if (have_last && key < last_key) {
      *right_pos_io = right_pos;
      *have_last_io = have_last;
      *last_key_io = last_key;
      io->out_rows = out_row;
      return 0;
    }
    last_key = key;
    have_last = 1;
    while (right_pos < build_rows) {
      if (!have_right) {
        cached_build = build_sel ? build_sel[right_pos] : right_pos;
        cached_rkey = (int64_t)right_keys[cached_build];
        have_right = 1;
      }
      if (cached_rkey < key) {
        right_pos++;
        have_right = 0;
        continue;
      }
      break;
    }
    if (right_pos < build_rows) {
      int matched = cached_rkey == key;
      uint64_t v8_a = 0;
      uint64_t v8_b = 0;
      memcpy(&v8_a, left8_a + probe * 8u, 8u);
      memcpy(&v8_b, left8_b + probe * 8u, 8u);
      out4_a[out_row] = left4_a[probe];
      out4_b[out_row] = left4_b[probe];
      memcpy(out8_a + out_row * 8u, &v8_a, 8u);
      memcpy(out8_b + out_row * 8u, &v8_b, 8u);
      out_right4[out_row] = right4[cached_build];
      out_row += (uint64_t)matched;
    }
    row++;
  }
  *right_pos_io = right_pos;
  *have_last_io = have_last;
  *last_key_io = last_key;
  io->out_rows = out_row;
  return 1;
}

static int lane_host_join_apply_merge(
    const lane_host_join *join, aigen_rel_io *io, uint64_t *right_pos_io,
    int *have_last_io, int64_t *last_key_io) {
  if (!join || join->kind != AIGEN_REL_JOIN_INNER || join->out_count == 0 ||
      io->in_rows == 0)
    return 1;
  if (!join->wide && join->right4.count == 0 && join->right8.count == 0 &&
      join->left4.count == 4 && join->left8.count == 0)
    return lane_host_join_apply_merge_left4(
        join, io, right_pos_io, have_last_io, last_key_io);
  if (!join->wide && join->left4.count == 2 && join->left8.count == 1 &&
      join->right4.count == 0 && join->right8.count == 0)
    return lane_host_join_apply_merge_left3_mixed(
        join, io, right_pos_io, have_last_io, last_key_io);
  if (!join->wide && join->left4.count == 2 && join->left8.count == 2 &&
      join->right4.count == 1 && join->right8.count == 0)
    return lane_host_join_apply_merge_left_mixed5(
        join, io, right_pos_io, have_last_io, last_key_io);
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  const void *build_key_data = io->build_col[join->right_key_column];
  if (!build_key_data)
    return 0;
  const void *left4_src[AIGEN_REL_MAX_COLUMNS];
  const void *left8_src[AIGEN_REL_MAX_COLUMNS];
  const void *right4_src[AIGEN_REL_MAX_COLUMNS];
  const void *right8_src[AIGEN_REL_MAX_COLUMNS];
  void *outputs[AIGEN_REL_MAX_COLUMNS];
  for (uint32_t i = 0; i < join->left4.count; ++i)
    left4_src[i] = io->in_col[join->left4.source[i]];
  for (uint32_t i = 0; i < join->left8.count; ++i)
    left8_src[i] = io->in_col[join->left8.source[i]];
  for (uint32_t i = 0; i < join->right4.count; ++i)
    right4_src[i] = io->build_col[join->right4.source[i]];
  for (uint32_t i = 0; i < join->right8.count; ++i)
    right8_src[i] = io->build_col[join->right8.source[i]];
  for (uint32_t i = 0; i < join->out_count; ++i)
    outputs[i] = io->out_col[i];
  uint64_t out_row = io->out_rows;
  uint64_t right_pos = *right_pos_io;
  int have_last = *have_last_io;
  int64_t last_key = *last_key_io;
  const uint64_t build_rows = io->build_rows;
#define LANE_MERGE_PROBE_LOOP(KEY_TYPE, LOAD_PROBE)                            \
  do {                                                                         \
    const KEY_TYPE *left =                                                     \
        (const KEY_TYPE *)io->in_col[join->left_key_column];                  \
    const KEY_TYPE *right_keys = (const KEY_TYPE *)build_key_data;            \
    uint64_t row = 0;                                                          \
    while (row < io->in_rows) {                                                \
      uint64_t probe = (LOAD_PROBE);                                           \
      int64_t key = (int64_t)left[probe];                                      \
      if (have_last && key < last_key) {                                       \
        *right_pos_io = right_pos;                                             \
        *have_last_io = have_last;                                             \
        *last_key_io = last_key;                                               \
        io->out_rows = out_row;                                                \
        return 0;                                                              \
      }                                                                        \
      last_key = key;                                                          \
      have_last = 1;                                                           \
      while (right_pos < build_rows) {                                         \
        uint64_t build_row = right_pos;                                        \
        uint64_t build = build_sel ? build_sel[build_row] : build_row;         \
        int64_t rkey = (int64_t)right_keys[build];                             \
        if (rkey < key) {                                                      \
          right_pos++;                                                         \
          continue;                                                            \
        }                                                                      \
        if (rkey == key) {                                                     \
          lane_host_join_copy_lists(                                           \
              &join->left4, &join->left8, &join->right4, &join->right8,        \
              left4_src, left8_src, right4_src, right8_src, outputs, probe,    \
              build, out_row);                                                 \
          out_row++;                                                           \
        }                                                                      \
        break;                                                                 \
      }                                                                        \
      row++;                                                                   \
    }                                                                          \
  } while (0)
  if (!join->wide) {
    if (in_sel)
      LANE_MERGE_PROBE_LOOP(int32_t, in_sel[row]);
    else
      LANE_MERGE_PROBE_LOOP(int32_t, row);
  } else {
    if (in_sel)
      LANE_MERGE_PROBE_LOOP(int64_t, in_sel[row]);
    else
      LANE_MERGE_PROBE_LOOP(int64_t, row);
  }
#undef LANE_MERGE_PROBE_LOOP
  *right_pos_io = right_pos;
  *have_last_io = have_last;
  *last_key_io = last_key;
  io->out_rows = out_row;
  return 1;
}

static void lane_host_join_apply_semi(const lane_host_join *join,
                                      aigen_rel_io *io) {
  if (join->out_count == 0 || io->in_rows == 0)
    return;
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  const uint32_t *slots = io->hash_slots;
  const uint32_t *next = io->build_next;
  const uint64_t mask = io->hash_mask;
  const uint64_t *join_filter = io->join_filter;
  const uint64_t join_filter_word_mask = io->join_filter_word_mask;
  const int keep_matched = join->kind == AIGEN_REL_JOIN_SEMI;
  const void *left4_src[AIGEN_REL_MAX_COLUMNS];
  const void *left8_src[AIGEN_REL_MAX_COLUMNS];
  void *outputs[AIGEN_REL_MAX_COLUMNS];
  for (uint32_t i = 0; i < join->left4.count; ++i)
    left4_src[i] = io->in_col[join->left4.source[i]];
  for (uint32_t i = 0; i < join->left8.count; ++i)
    left8_src[i] = io->in_col[join->left8.source[i]];
  for (uint32_t i = 0; i < join->out_count; ++i)
    outputs[i] = io->out_col[i];
  uint64_t out_row = io->out_rows;
  if (!join->wide && !join_filter && !in_sel &&
      join->out_count == 2 && join->left4.count == 2 &&
      join->left8.count == 0 && join->right4.count == 0 &&
      join->right8.count == 0) {
    const int32_t *left =
        (const int32_t *)io->in_col[join->left_key_column];
    const int32_t *right =
        (const int32_t *)io->build_col[join->right_key_column];
    const int32_t *src_a = (const int32_t *)left4_src[0];
    const int32_t *src_b = (const int32_t *)left4_src[1];
    int32_t *dst_a = (int32_t *)outputs[join->left4.out_index[0]];
    int32_t *dst_b = (int32_t *)outputs[join->left4.out_index[1]];
    int64_t min_key = INT64_MAX;
    int64_t max_key = INT64_MIN;
    int bitset_key = io->build_rows > 0 && io->build_rows <= 65536u;
    if (bitset_key) {
      for (uint64_t br = 0; br < io->build_rows; ++br) {
        uint64_t b = build_sel ? build_sel[br] : br;
        int64_t key = (int64_t)right[b];
        if (key < min_key)
          min_key = key;
        if (key > max_key)
          max_key = key;
      }
      if (max_key < min_key || max_key - min_key >= 131072)
        bitset_key = 0;
    }
    if (bitset_key) {
      uint32_t span = (uint32_t)(max_key - min_key + 1);
      uint64_t *bits = calloc(((size_t)span + 63u) >> 6, sizeof(*bits));
      if (bits) {
        for (uint64_t br = 0; br < io->build_rows; ++br) {
          uint64_t b = build_sel ? build_sel[br] : br;
          uint32_t offset = (uint32_t)((int64_t)right[b] - min_key);
          bits[offset >> 6] |= 1ull << (offset & 63u);
        }
        for (uint64_t row = 0; row < io->in_rows; ++row) {
          int64_t key = (int64_t)left[row];
          int matched = 0;
          if (key >= min_key && key <= max_key) {
            uint32_t offset = (uint32_t)(key - min_key);
            matched = (int)((bits[offset >> 6] >> (offset & 63u)) & 1u);
          }
          if ((matched != 0) == keep_matched) {
            dst_a[out_row] = src_a[row];
            dst_b[out_row] = src_b[row];
            out_row++;
          }
        }
        free(bits);
        io->out_rows = out_row;
        return;
      }
    }
    for (uint64_t row = 0; row < io->in_rows; ++row) {
      int64_t key = (int64_t)left[row];
      uint64_t hash = 0xcbf29ce484222325ull ^ (uint64_t)key;
      hash *= 0x100000001b3ull;
      hash ^= hash >> 29;
      uint32_t entry = slots[hash & mask];
      int matched = 0;
      while (entry != 0) {
        uint64_t build_row = (uint64_t)entry - 1u;
        uint64_t build = build_sel ? build_sel[build_row] : build_row;
        if ((int64_t)right[build] == key) {
          matched = 1;
          break;
        }
        entry = next[build_row];
      }
      if ((matched != 0) == keep_matched) {
        dst_a[out_row] = src_a[row];
        dst_b[out_row] = src_b[row];
        out_row++;
      }
    }
    io->out_rows = out_row;
    return;
  }

#define LANE_HOST_JOIN_EMIT_LEFT()                                             \
  do {                                                                         \
    for (uint32_t i = 0; i < join->left4.count; ++i)                           \
      ((int32_t *)outputs[join->left4.out_index[i]])[out_row] =                \
          ((const int32_t *)left4_src[i])[probe];                              \
    for (uint32_t i = 0; i < join->left8.count; ++i) {                         \
      uint64_t value;                                                          \
      memcpy(&value, (const char *)left8_src[i] + probe * 8u, 8u);             \
      memcpy((char *)outputs[join->left8.out_index[i]] + out_row * 8u, &value, \
             8u);                                                             \
    }                                                                          \
    out_row++;                                                                 \
  } while (0)

#define LANE_HOST_JOIN_SEMI_LOOP(KEY_TYPE, LOAD_PROBE, FILTERED)               \
  do {                                                                         \
    const KEY_TYPE *left =                                                     \
        (const KEY_TYPE *)io->in_col[join->left_key_column];                  \
    const KEY_TYPE *right =                                                    \
        (const KEY_TYPE *)io->build_col[join->right_key_column];              \
    while (row < io->in_rows) {                                                \
      uint64_t probe = (LOAD_PROBE);                                           \
      int64_t key = (int64_t)left[probe];                                      \
      uint64_t hash = 0xcbf29ce484222325ull ^ (uint64_t)key;                   \
      hash *= 0x100000001b3ull;                                                \
      hash ^= hash >> 29;                                                      \
      if (FILTERED) {                                                          \
        uint64_t mixed = hash * 0x9e3779b97f4a7c15ull;                         \
        uint64_t w = join_filter[(mixed >> 32) & join_filter_word_mask];       \
        uint64_t need = (1ull << (mixed & 63u)) |                              \
                        (1ull << ((mixed >> 6) & 63u));                        \
        if ((w & need) != need) {                                              \
          if (!keep_matched)                                                   \
            LANE_HOST_JOIN_EMIT_LEFT();                                        \
          row++;                                                               \
          continue;                                                            \
        }                                                                      \
      }                                                                        \
      uint32_t entry = slots[hash & mask];                                     \
      int matched = 0;                                                         \
      while (entry != 0) {                                                     \
        uint64_t build_row = (uint64_t)entry - 1u;                             \
        uint64_t build = build_sel ? build_sel[build_row] : build_row;         \
        if ((int64_t)right[build] == key) {                                    \
          matched = 1;                                                         \
          break;                                                               \
        }                                                                      \
        entry = next[build_row];                                               \
      }                                                                        \
      if ((matched != 0) == keep_matched)                                      \
        LANE_HOST_JOIN_EMIT_LEFT();                                            \
      row++;                                                                   \
    }                                                                          \
  } while (0)

#define LANE_HOST_JOIN_SEMI_ALL(FILTERED)                                      \
  do {                                                                         \
    if (!join->wide) {                                                         \
      uint64_t row = 0;                                                        \
      if (in_sel)                                                              \
        LANE_HOST_JOIN_SEMI_LOOP(int32_t, in_sel[row], FILTERED);             \
      else                                                                     \
        LANE_HOST_JOIN_SEMI_LOOP(int32_t, row, FILTERED);                     \
    } else {                                                                   \
      uint64_t row = 0;                                                        \
      if (in_sel)                                                              \
        LANE_HOST_JOIN_SEMI_LOOP(int64_t, in_sel[row], FILTERED);             \
      else                                                                     \
        LANE_HOST_JOIN_SEMI_LOOP(int64_t, row, FILTERED);                     \
    }                                                                          \
  } while (0)

  if (join_filter)
    LANE_HOST_JOIN_SEMI_ALL(1);
  else
    LANE_HOST_JOIN_SEMI_ALL(0);
#undef LANE_HOST_JOIN_SEMI_ALL
#undef LANE_HOST_JOIN_SEMI_LOOP
#undef LANE_HOST_JOIN_EMIT_LEFT
  io->out_rows = out_row;
}

static void lane_host_join_apply_swap(const lane_host_join *join,
                                      aigen_rel_io *io) {
  if (io->in_rows == 0 || !io->match_flags)
    return;
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  const uint32_t *slots = io->hash_slots;
  const uint32_t *next = io->build_next;
  const uint64_t mask = io->hash_mask;
  const uint64_t *join_filter = io->join_filter;
  const uint64_t join_filter_word_mask = io->join_filter_word_mask;
  uint8_t *flags = io->match_flags;

#define LANE_HOST_JOIN_SWAP_LOOP(KEY_TYPE, LOAD_PROBE, FILTERED)               \
  do {                                                                         \
    const KEY_TYPE *probe_keys =                                               \
        (const KEY_TYPE *)io->in_col[join->right_key_column];                  \
    const KEY_TYPE *build_keys =                                               \
        (const KEY_TYPE *)io->build_col[join->left_key_column];                \
    while (row < io->in_rows) {                                                \
      uint64_t probe = (LOAD_PROBE);                                           \
      int64_t key = (int64_t)probe_keys[probe];                                \
      uint64_t hash = 0xcbf29ce484222325ull ^ (uint64_t)key;                   \
      hash *= 0x100000001b3ull;                                                \
      hash ^= hash >> 29;                                                      \
      if (FILTERED) {                                                          \
        uint64_t mixed = hash * 0x9e3779b97f4a7c15ull;                         \
        uint64_t w = join_filter[(mixed >> 32) & join_filter_word_mask];       \
        uint64_t need = (1ull << (mixed & 63u)) |                              \
                        (1ull << ((mixed >> 6) & 63u));                        \
        if ((w & need) != need) {                                              \
          row++;                                                               \
          continue;                                                            \
        }                                                                      \
      }                                                                        \
      uint32_t entry = slots[hash & mask];                                     \
      while (entry != 0) {                                                     \
        uint64_t build_row = (uint64_t)entry - 1u;                             \
        uint64_t build = build_sel ? build_sel[build_row] : build_row;         \
        if ((int64_t)build_keys[build] == key)                                 \
          flags[build_row] = 1;                                                \
        entry = next[build_row];                                               \
      }                                                                        \
      row++;                                                                   \
    }                                                                          \
  } while (0)

#define LANE_HOST_JOIN_SWAP_ALL(FILTERED)                                      \
  do {                                                                         \
    if (!join->wide) {                                                         \
      uint64_t row = 0;                                                        \
      if (in_sel)                                                              \
        LANE_HOST_JOIN_SWAP_LOOP(int32_t, in_sel[row], FILTERED);             \
      else                                                                     \
        LANE_HOST_JOIN_SWAP_LOOP(int32_t, row, FILTERED);                     \
    } else {                                                                   \
      uint64_t row = 0;                                                        \
      if (in_sel)                                                              \
        LANE_HOST_JOIN_SWAP_LOOP(int64_t, in_sel[row], FILTERED);             \
      else                                                                     \
        LANE_HOST_JOIN_SWAP_LOOP(int64_t, row, FILTERED);                     \
    }                                                                          \
  } while (0)

  if (join_filter)
    LANE_HOST_JOIN_SWAP_ALL(1);
  else
    LANE_HOST_JOIN_SWAP_ALL(0);
#undef LANE_HOST_JOIN_SWAP_ALL
#undef LANE_HOST_JOIN_SWAP_LOOP
}

static int lane_host_join_apply_swap_merge(
    const lane_host_join *join, aigen_rel_io *io, uint64_t left_rows,
    uint64_t *left_pos_io, int *have_last_io, int64_t *last_key_io) {
  if (!join || !io->match_flags || io->in_rows == 0)
    return 1;
  const void *probe_data = io->in_col[join->right_key_column];
  const void *left_data = io->build_col[join->left_key_column];
  if (!probe_data || !left_data)
    return 0;
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  uint8_t *flags = io->match_flags;
  uint64_t left_pos = *left_pos_io;
  int have_last = *have_last_io;
  int64_t last_key = *last_key_io;
#define LANE_SWAP_MERGE_LOOP(KEY_TYPE, LOAD_PROBE)                             \
  do {                                                                         \
    const KEY_TYPE *probe_keys = (const KEY_TYPE *)probe_data;                 \
    const KEY_TYPE *left_keys = (const KEY_TYPE *)left_data;                   \
    uint64_t row = 0;                                                          \
    while (row < io->in_rows) {                                                \
      uint64_t probe = (LOAD_PROBE);                                           \
      int64_t key = (int64_t)probe_keys[probe];                                \
      if (have_last && key < last_key) {                                       \
        *left_pos_io = left_pos;                                               \
        *have_last_io = have_last;                                             \
        *last_key_io = last_key;                                               \
        return 0;                                                              \
      }                                                                        \
      last_key = key;                                                          \
      have_last = 1;                                                           \
      while (left_pos < left_rows) {                                           \
        uint64_t build = build_sel ? build_sel[left_pos] : left_pos;           \
        int64_t other = (int64_t)left_keys[build];                             \
        if (other < key)                                                       \
          left_pos++;                                                          \
        else                                                                   \
          break;                                                               \
      }                                                                        \
      if (left_pos < left_rows) {                                              \
        uint64_t build = build_sel ? build_sel[left_pos] : left_pos;           \
        if ((int64_t)left_keys[build] == key)                                  \
          flags[left_pos] = 1;                                                 \
      }                                                                        \
      row++;                                                                   \
    }                                                                          \
  } while (0)
  if (!join->wide) {
    if (in_sel)
      LANE_SWAP_MERGE_LOOP(int32_t, in_sel[row]);
    else
      LANE_SWAP_MERGE_LOOP(int32_t, row);
  } else {
    if (in_sel)
      LANE_SWAP_MERGE_LOOP(int64_t, in_sel[row]);
    else
      LANE_SWAP_MERGE_LOOP(int64_t, row);
  }
#undef LANE_SWAP_MERGE_LOOP
  *left_pos_io = left_pos;
  *have_last_io = have_last;
  *last_key_io = last_key;
  return 1;
}

static int lane_host_join_admit_sample(const lane_host_join *join,
                                       const aigen_rel_io *io) {
  if (io->build_rows <= 64u || io->in_rows <= 4096u)
    return 1;
  uint64_t sample = io->in_rows < 256 ? io->in_rows : 256;
  if (sample == 0)
    return 0;
  const uint64_t *in_sel = io->in_sel;
  const uint64_t *build_sel = io->build_sel;
  const uint32_t *slots = io->hash_slots;
  const uint32_t *next = io->build_next;
  const uint64_t mask = io->hash_mask;
  uint64_t matched = 0;
  for (uint64_t row = 0; row < sample; ++row) {
    uint64_t probe = in_sel ? in_sel[row] : row;
    int64_t key;
    if (!join->wide)
      key = ((const int32_t *)io->in_col[join->left_key_column])[probe];
    else
      key = ((const int64_t *)io->in_col[join->left_key_column])[probe];
    uint64_t hash = 0xcbf29ce484222325ull ^ (uint64_t)key;
    hash *= 0x100000001b3ull;
    hash ^= hash >> 29;
    uint32_t entry = slots[hash & mask];
    while (entry != 0) {
      uint64_t build_row = (uint64_t)entry - 1u;
      uint64_t build = build_sel ? build_sel[build_row] : build_row;
      int64_t other;
      if (!join->wide)
        other = ((const int32_t *)io->build_col[join->right_key_column])[build];
      else
        other = ((const int64_t *)io->build_col[join->right_key_column])[build];
      if (other == key) {
        matched++;
        break;
      }
      entry = next[build_row];
    }
  }
  return aigen_rel_policy_join_host_probe_admit(sample, matched);
}

/* Dense-domain direct-probe join for single integer/date keys. Returns 1 when
 * handled, 0 to fall back to the generic hash join, -1 on allocation error. */
int aigen_rel_join_host_only(const aigen_rel_plan *plan, uint32_t node_index) {
  if (!plan || node_index >= plan->node_count)
    return 0;
  const aigen_rel_node *node = &plan->node[node_index];
  if (node->kind != AIGEN_REL_NODE_JOIN || node->u.join.key_count != 1)
    return 0;
  uint32_t left_expr = node->u.join.left_key[0];
  uint32_t right_expr = node->u.join.right_key[0];
  if (left_expr >= plan->expr_count || right_expr >= plan->expr_count)
    return 0;
  const aigen_rel_expr *left_key = &plan->expr[left_expr];
  const aigen_rel_expr *right_key = &plan->expr[right_expr];
  if (left_key->kind != AIGEN_REL_EXPR_COLUMN ||
      right_key->kind != AIGEN_REL_EXPR_COLUMN)
    return 0;
  const aigen_rel_node *left = &plan->node[node->u.join.left];
  const aigen_rel_node *right = &plan->node[node->u.join.right];
  if (left_key->column >= left->out_count || right_key->column >= right->out_count)
    return 0;
  aigen_rel_type type = left->out_types[left_key->column];
  if (type != right->out_types[right_key->column] ||
      !lane_join_key_supported(type))
    return 0;
  uint32_t build_node = node->u.join.right;
  if (build_node >= plan->node_count)
    return 0;
  const aigen_rel_node *build = &plan->node[build_node];
  if (build->kind != AIGEN_REL_NODE_JOIN)
    return 0;
  return build->u.join.kind == AIGEN_REL_JOIN_SEMI ||
         build->u.join.kind == AIGEN_REL_JOIN_ANTI;
}

/* Single fixed-width column join keys use a host hash build with the exact
 * layout the generated probe kernel expects, so the generated build function
 * is skipped on the normal build side. Swapped semi/anti build sides keep
 * their generated build kernel: skipping it shifted the shared streamed probe
 * code and regressed the q4-style streamed join by about 3.5 ms. */
int aigen_rel_join_host_build(const aigen_rel_plan *plan, uint32_t node_index,
                              int swap) {
  if (!plan || node_index >= plan->node_count || swap)
    return 0;
  const aigen_rel_node *node = &plan->node[node_index];
  if (node->kind != AIGEN_REL_NODE_JOIN || node->u.join.key_count != 1)
    return 0;
  uint32_t build_node = swap ? node->u.join.left : node->u.join.right;
  uint32_t probe_node = swap ? node->u.join.right : node->u.join.left;
  if (build_node >= plan->node_count || probe_node >= plan->node_count)
    return 0;
  uint32_t build_expr_index =
      swap ? node->u.join.left_key[0] : node->u.join.right_key[0];
  uint32_t probe_expr_index =
      swap ? node->u.join.right_key[0] : node->u.join.left_key[0];
  if (build_expr_index >= plan->expr_count ||
      probe_expr_index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *build_expr = &plan->expr[build_expr_index];
  const aigen_rel_expr *probe_expr = &plan->expr[probe_expr_index];
  if (build_expr->kind != AIGEN_REL_EXPR_COLUMN ||
      probe_expr->kind != AIGEN_REL_EXPR_COLUMN)
    return 0;
  const aigen_rel_node *build = &plan->node[build_node];
  const aigen_rel_node *probe = &plan->node[probe_node];
  if (build_expr->column >= build->out_count ||
      probe_expr->column >= probe->out_count)
    return 0;
  aigen_rel_type type = build->out_types[build_expr->column];
  if (type != probe->out_types[probe_expr->column] ||
      !lane_join_key_supported(type))
    return 0;
  return 1;
}

static int lane_join_sorted_merge(const aigen_rel_plan *plan,
                                  const aigen_rel_node *node,
                                  const aigen_rel_table *left,
                                  const aigen_rel_table *right,
                                  aigen_rel_table *output,
                                  aigen_rel_node_profile *profile, char *error,
                                  size_t capacity) {
  if (!plan || !node || !left || !right || !output ||
      node->kind != AIGEN_REL_NODE_JOIN ||
      (node->u.join.kind != AIGEN_REL_JOIN_INNER &&
       node->u.join.kind != AIGEN_REL_JOIN_SEMI &&
       node->u.join.kind != AIGEN_REL_JOIN_ANTI) ||
      node->u.join.key_count != 1 || left->rows == 0 || right->rows == 0)
    return 0;
  const aigen_rel_join_kind kind = node->u.join.kind;
  uint32_t left_expr = node->u.join.left_key[0];
  uint32_t right_expr = node->u.join.right_key[0];
  if (left_expr >= plan->expr_count || right_expr >= plan->expr_count)
    return 0;
  const aigen_rel_expr *left_key = &plan->expr[left_expr];
  const aigen_rel_expr *right_key = &plan->expr[right_expr];
  if (left_key->kind != AIGEN_REL_EXPR_COLUMN ||
      right_key->kind != AIGEN_REL_EXPR_COLUMN ||
      left_key->column >= left->column_count ||
      right_key->column >= right->column_count || !left->data[left_key->column] ||
      !right->data[right_key->column] ||
      left->types[left_key->column] != right->types[right_key->column] ||
      !lane_join_key_supported(left->types[left_key->column]))
    return 0;
  int64_t previous = lane_join_key_value(right, right_key->column, 0);
  for (uint64_t row = 1; row < right->rows; ++row) {
    int64_t value = lane_join_key_value(right, right_key->column, row);
    if (kind == AIGEN_REL_JOIN_INNER ? value <= previous : value < previous)
      return 0;
    previous = value;
  }
  previous = lane_join_key_value(left, left_key->column, 0);
  for (uint64_t row = 1; row < left->rows; ++row) {
    int64_t value = lane_join_key_value(left, left_key->column, row);
    if (value < previous)
      return 0;
    previous = value;
  }
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  if (kind == AIGEN_REL_JOIN_INNER) {
    for (uint32_t c = 0; c < node->out_count; ++c) {
      uint8_t side = node->u.join.out_side[c];
      uint32_t source_col = node->u.join.out_column[c];
      const aigen_rel_table *source = side ? right : left;
      if (source_col >= source->column_count || !source->data[source_col])
        return 0;
      bases[c] = source->base[source_col] ? source->base[source_col] : "";
    }
  } else {
    if (node->out_count > left->column_count)
      return 0;
    for (uint32_t c = 0; c < node->out_count; ++c) {
      if (!left->data[c])
        return 0;
      bases[c] = left->base[c] ? left->base[c] : "";
    }
  }
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             left->rows, bases, error, capacity))
    return -1;
  uint64_t right_pos = 0;
  uint64_t out_row = 0;
  for (uint64_t row = 0; row < left->rows; ++row) {
    int64_t key = lane_join_key_value(left, left_key->column, row);
    while (right_pos < right->rows) {
      int64_t other = lane_join_key_value(right, right_key->column, right_pos);
      if (other < key)
        right_pos++;
      else
        break;
    }
    int found = right_pos < right->rows &&
                lane_join_key_value(right, right_key->column, right_pos) ==
                    key;
    if (kind == AIGEN_REL_JOIN_INNER) {
      if (found)
        lane_join_copy_matched(node, left, right, row, right_pos, output,
                               out_row++);
    } else if (found == (kind == AIGEN_REL_JOIN_SEMI)) {
      lane_join_copy_left(node, left, row, output, out_row++);
    }
  }
  output->rows = out_row;
  if (profile) {
    profile->buckets = 0;
    profile->join_domain = 0;
    profile->join_sorted_merge = 1;
    profile->join_host_probe = 0;
  }
  return 1;
}

static int lane_join_direct(const aigen_rel_plan *plan,
                            const aigen_rel_node *node,
                            const aigen_rel_table *left,
                            const aigen_rel_table *right,
                            int allow_hash_fallback, aigen_rel_table *output,
                            aigen_rel_node_profile *profile, char *error,
                            size_t capacity) {
  if (node->u.join.key_count != 1)
    return 0;
  uint32_t left_expr = node->u.join.left_key[0];
  uint32_t right_expr = node->u.join.right_key[0];
  if (left_expr >= plan->expr_count || right_expr >= plan->expr_count)
    return 0;
  const aigen_rel_expr *left_key = &plan->expr[left_expr];
  const aigen_rel_expr *right_key = &plan->expr[right_expr];
  if (left_key->kind != AIGEN_REL_EXPR_COLUMN ||
      right_key->kind != AIGEN_REL_EXPR_COLUMN ||
      left_key->column >= left->column_count ||
      right_key->column >= right->column_count)
    return 0;
  aigen_rel_type type = left->types[left_key->column];
  if (type != right->types[right_key->column] ||
      !lane_join_key_supported(type))
    return 0;
  if (!left->data[left_key->column] || !right->data[right_key->column])
    return 0;
  if (left->rows >= UINT32_MAX || right->rows >= UINT32_MAX)
    return 0;
  if (!allow_hash_fallback && (left->rows == 0 || right->rows == 0))
    return 0;
  int64_t min_value = 0;
  int64_t max_value = 0;
  uint64_t span = 0;
  if (right->rows > 0) {
    min_value = lane_join_key_value(right, right_key->column, 0);
    max_value = min_value;
    for (uint64_t row = 1; row < right->rows; ++row) {
      int64_t value = lane_join_key_value(right, right_key->column, row);
      if (value < min_value)
        min_value = value;
      if (value > max_value)
        max_value = value;
    }
    span = (uint64_t)max_value - (uint64_t)min_value + 1u;
  }
  int direct_mode = aigen_rel_policy_join_domain_admit(
      right->rows, left->rows, span);
  if (!direct_mode && !allow_hash_fallback)
    return 0;
  uint32_t *heads = NULL;
  uint32_t *slots = NULL;
  uint32_t *next = NULL;
  int direct_runs = 0;
  uint64_t hash_capacity = 1;
  uint32_t max_chain = 0;
  if (direct_mode) {
    int t2_i32 = node->out_types[2] == AIGEN_REL_TYPE_I32 ||
                 node->out_types[2] == AIGEN_REL_TYPE_DATE;
    int t3_i32 = node->out_types[3] == AIGEN_REL_TYPE_I32 ||
                 node->out_types[3] == AIGEN_REL_TYPE_DATE;
    int want_inner4 =
        node->u.join.kind == AIGEN_REL_JOIN_INNER && node->out_count == 4 &&
        node->out_types[0] == AIGEN_REL_TYPE_STR &&
        node->out_types[1] == AIGEN_REL_TYPE_STR && t2_i32 && t3_i32 &&
        node->u.join.out_side[0] == 0 && node->u.join.out_side[1] == 0 &&
        node->u.join.out_side[2] == 0 && node->u.join.out_side[3] == 1;
    const int32_t *right_keys = NULL;
    if (want_inner4 && !right->selection &&
        (right->types[right_key->column] == AIGEN_REL_TYPE_I32 ||
         right->types[right_key->column] == AIGEN_REL_TYPE_DATE)) {
      right_keys = (const int32_t *)right->data[right_key->column];
      if (right_keys) {
        heads = calloc((size_t)span, sizeof(*heads));
        next = calloc((size_t)span, sizeof(*next));
        if (!heads || !next) {
          free(heads); free(next);
          return allow_hash_fallback ? -1 : 0;
        }
        direct_runs = 1;
        uint64_t row = 0;
        while (row < right->rows) {
          int64_t key = (int64_t)right_keys[row];
          if (row > 0 && key < (int64_t)right_keys[row - 1]) {
            direct_runs = 0;
            break;
          }
          uint64_t end = row + 1u;
          while (end < right->rows && (int64_t)right_keys[end] == key)
            end++;
          uint64_t slot = (uint64_t)key - (uint64_t)min_value;
          heads[slot] = (uint32_t)(row + 1u);
          uint32_t length = (uint32_t)(end - row);
          next[slot] = length;
          if (length > max_chain)
            max_chain = length;
          row = end;
        }
        if (!direct_runs) {
          free(heads); free(next);
          heads = NULL; next = NULL; max_chain = 0;
        }
      }
    }
    if (!direct_runs) {
      heads = calloc((size_t)span, sizeof(*heads));
      next = malloc((size_t)right->rows * sizeof(*next));
      uint32_t *counts = calloc((size_t)span, sizeof(*counts));
      if (!heads || !next || !counts) {
        free(heads); free(next); free(counts);
        return allow_hash_fallback ? -1 : 0;
      }
      if (!right->selection &&
          (right->types[right_key->column] == AIGEN_REL_TYPE_I32 ||
           right->types[right_key->column] == AIGEN_REL_TYPE_DATE)) {
        const int32_t *rkeys =
            (const int32_t *)right->data[right_key->column];
        uint64_t row = 0;
        while (row < right->rows) {
          int64_t key = (int64_t)rkeys[row];
          uint64_t slot = (uint64_t)key - (uint64_t)min_value;
          uint32_t head = heads[slot];
          uint32_t length = counts[slot];
          next[row] = head;
          head = (uint32_t)(row + 1u);
          length++;
          uint64_t next_row = row + 1u;
          while (next_row < right->rows &&
                 (int64_t)rkeys[next_row] == key) {
            next[next_row] = head;
            head = (uint32_t)(next_row + 1u);
            length++;
            next_row++;
          }
          heads[slot] = head;
          counts[slot] = length;
          if (length > max_chain)
            max_chain = length;
          row = next_row;
        }
      } else {
        for (uint64_t row = 0; row < right->rows; ++row) {
          int64_t key = lane_join_key_value(right, right_key->column, row);
          uint64_t slot = (uint64_t)key - (uint64_t)min_value;
          next[row] = heads[slot];
          heads[slot] = (uint32_t)(row + 1u);
          uint32_t length = ++counts[slot];
          if (length > max_chain)
            max_chain = length;
        }
      }
      free(counts);
    }
    if (left->rows > right->rows) {
      /* Probe-heavy direct domains fall back when the leading sample has
       * dense matches, keeping high-fanout JIT probe shapes on their path. */
      uint64_t sample = left->rows < 256u ? left->rows : 256u;
      uint64_t matched = 0;
      for (uint64_t row = 0; row < sample; ++row) {
        int64_t key = lane_join_key_value(left, left_key->column, row);
        if (key >= min_value && key <= max_value &&
            heads[(uint64_t)key - (uint64_t)min_value] != 0)
          matched++;
      }
      if (matched > sample / 3u) {
        free(heads);
        free(next);
        return 0;
      }
    }
  } else {
    hash_capacity =
        aigen_rel_policy_join_buckets(right->rows, left->rows);
    if (hash_capacity < 16)
      hash_capacity = 16;
    slots = calloc((size_t)hash_capacity, sizeof(*slots));
    next = malloc((size_t)(right->rows ? right->rows : 1u) * sizeof(*next));
    if (!slots || !next) {
      free(slots);
      free(next);
      if (allow_hash_fallback) {
        lane_error(error, capacity, "rel lane: join scratch allocation failed");
        return -1;
      }
      return 0;
    }
    uint64_t mask = hash_capacity - 1u;
    for (uint64_t row = 0; row < right->rows; ++row) {
      int64_t key = lane_join_key_value(right, right_key->column, row);
      uint64_t hash = (uint64_t)key * 11400714819323198485ull;
      uint64_t slot = hash & mask;
      next[row] = slots[slot];
      slots[slot] = (uint32_t)(row + 1u);
    }
    for (uint64_t slot = 0; slot < hash_capacity; ++slot) {
      uint32_t length = 0;
      for (uint32_t entry = slots[slot]; entry != 0; entry = next[entry - 1u])
        length++;
      if (length > max_chain)
        max_chain = length;
    }
  }
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  aigen_rel_join_kind kind = node->u.join.kind;
  if (kind == AIGEN_REL_JOIN_INNER || kind == AIGEN_REL_JOIN_LEFT) {
    for (uint32_t c = 0; c < node->out_count; ++c) {
      uint8_t side = node->u.join.out_side[c];
      uint32_t source_col = node->u.join.out_column[c];
      const aigen_rel_table *source = side ? right : left;
      if (source_col >= source->column_count || !source->data[source_col]) {
        free(heads);
        free(slots);
        free(next);
        return 0;
      }
      bases[c] = source->base[source_col] ? source->base[source_col] : "";
    }
  } else {
    for (uint32_t c = 0; c < node->out_count; ++c)
      bases[c] = left->base[c] ? left->base[c] : "";
  }
  uint64_t out_capacity = left->rows;
  if (kind == AIGEN_REL_JOIN_INNER || kind == AIGEN_REL_JOIN_LEFT) {
    uint64_t fanout = max_chain ? max_chain : 1u;
    if (left->rows > UINT64_MAX / fanout) {
      free(heads);
      free(slots);
      free(next);
        if (allow_hash_fallback) {
        lane_error(error, capacity, "rel lane: join output overflow");
        return -1;
      }
      return 0;
    }
    out_capacity = left->rows * fanout;
  }
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             out_capacity, bases, error, capacity)) {
    free(heads);
    free(slots);
    free(next);
    return -1;
  }
  uint64_t mask = hash_capacity - 1u;
  uint64_t out_row = 0;
  int direct_inner4 = 0;
  const aigen_raw_slice *fast_ls0 = NULL;
  const aigen_raw_slice *fast_ls1 = NULL;
  const int32_t *fast_l4 = NULL;
  const int32_t *fast_r4 = NULL;
  aigen_raw_slice *fast_os0 = NULL;
  aigen_raw_slice *fast_os1 = NULL;
  int32_t *fast_o4a = NULL;
  int32_t *fast_o4b = NULL;
  if (direct_mode && kind == AIGEN_REL_JOIN_INNER && node->out_count == 4 &&
      node->out_types[0] == AIGEN_REL_TYPE_STR &&
      node->out_types[1] == AIGEN_REL_TYPE_STR &&
      (node->out_types[2] == AIGEN_REL_TYPE_I32 ||
       node->out_types[2] == AIGEN_REL_TYPE_DATE) &&
      (node->out_types[3] == AIGEN_REL_TYPE_I32 ||
       node->out_types[3] == AIGEN_REL_TYPE_DATE) &&
      node->u.join.out_side[0] == 0 && node->u.join.out_side[1] == 0 &&
      node->u.join.out_side[2] == 0 && node->u.join.out_side[3] == 1) {
    fast_ls0 = (const aigen_raw_slice *)
        left->data[node->u.join.out_column[0]];
    fast_ls1 = (const aigen_raw_slice *)
        left->data[node->u.join.out_column[1]];
    fast_l4 = (const int32_t *)left->data[node->u.join.out_column[2]];
    fast_r4 = (const int32_t *)right->data[node->u.join.out_column[3]];
    fast_os0 = (aigen_raw_slice *)output->data[0];
    fast_os1 = (aigen_raw_slice *)output->data[1];
    fast_o4a = (int32_t *)output->data[2];
    fast_o4b = (int32_t *)output->data[3];
    direct_inner4 = fast_ls0 && fast_ls1 && fast_l4 && fast_r4 &&
                    fast_os0 && fast_os1 && fast_o4a && fast_o4b;
  }
  for (uint64_t row = 0; row < left->rows; ++row) {
    int64_t key = lane_join_key_value(left, left_key->column, row);
    uint32_t head = 0;
    if (direct_mode) {
      if (key >= min_value && key <= max_value)
        head = heads[(uint64_t)key - (uint64_t)min_value];
    } else {
      uint64_t hash = (uint64_t)key * 11400714819323198485ull;
      head = slots[hash & mask];
    }
    if (kind == AIGEN_REL_JOIN_INNER) {
      if (direct_inner4) {
        uint64_t lp = left->selection ? left->selection[row] : row;
        if (direct_runs) {
          if (head != 0) {
            uint32_t start = head - 1u;
            uint32_t length =
                next[(uint64_t)key - (uint64_t)min_value];
            for (uint32_t j = length; j-- > 0;) {
              uint32_t build_row = start + j;
              fast_os0[out_row] = fast_ls0[lp];
              fast_os1[out_row] = fast_ls1[lp];
              fast_o4a[out_row] = fast_l4[lp];
              fast_o4b[out_row] = fast_r4[build_row];
              out_row++;
            }
          }
        } else {
          for (uint32_t entry = head; entry != 0; entry = next[entry - 1u]) {
            uint64_t build_row = (uint64_t)entry - 1u;
            uint64_t rp =
                right->selection ? right->selection[build_row] : build_row;
            fast_os0[out_row] = fast_ls0[lp];
            fast_os1[out_row] = fast_ls1[lp];
            fast_o4a[out_row] = fast_l4[lp];
            fast_o4b[out_row] = fast_r4[rp];
            out_row++;
          }
        }
      } else {
        for (uint32_t entry = head; entry != 0; entry = next[entry - 1u]) {
          uint32_t build_row = entry - 1u;
          if (!direct_mode &&
              lane_join_key_value(right, right_key->column, build_row) != key)
            continue;
          lane_join_copy_matched(node, left, right, row, build_row, output,
                                 out_row++);
        }
      }
    } else if (kind == AIGEN_REL_JOIN_LEFT) {
      uint32_t entry = head;
      int matched = 0;
      for (; entry != 0; entry = next[entry - 1u]) {
        uint32_t build_row = entry - 1u;
        if (!direct_mode &&
            lane_join_key_value(right, right_key->column, build_row) != key)
          continue;
        matched = 1;
        lane_join_copy_matched(node, left, right, row, build_row, output,
                               out_row++);
      }
      if (!matched)
        lane_join_copy_left_unmatched(node, left, right, row, output,
                                      out_row++);
    } else {
      int found = 0;
      if (head != 0) {
        if (direct_mode) {
          found = 1;
        } else {
          for (uint32_t entry = head; entry != 0; entry = next[entry - 1u]) {
            if (lane_join_key_value(right, right_key->column, entry - 1u) ==
                key) {
              found = 1;
              break;
            }
          }
        }
      }
      if (kind == AIGEN_REL_JOIN_SEMI) {
        if (found)
          lane_join_copy_left(node, left, row, output, out_row++);
      } else if (!found) {
        lane_join_copy_left(node, left, row, output, out_row++);
      }
    }
  }
  output->rows = out_row;
  if (profile) {
    profile->buckets = direct_mode ? span : hash_capacity;
    profile->join_domain = direct_mode ? 1u : 0u;
  }
  free(heads);
  free(slots);
  free(next);
  return 1;
}

static int lane_join_probe_ensure(aigen_rel_lane *lane,
                                  const aigen_rel_plan *plan,
                                  uint32_t node_index, char *error,
                                  size_t capacity) {
  if (lane->join_probe[node_index])
    return 1;
  if (!lane->engine) {
    jitkit_config config = {0};
    config.opt_level = 0;
    config.pipeline = "function(mem2reg)";
    config.max_object_bytes = 8u << 20;
    jitkit_target_info host;
    if (jitkit_target_host(&host, error, capacity) != JITKIT_OK)
      return 0;
    config.triple = host.triple;
    config.cpu = host.cpu;
    config.features = host.features;
    if (jitkit_create(&config, &lane->engine, error, capacity) != JITKIT_OK)
      return 0;
    if (jitkit_add_host_symbol(lane->engine, "memcpy", (void *)&memcpy,
                               error, capacity) != JITKIT_OK ||
        jitkit_add_host_symbol(lane->engine, "memset", (void *)&memset,
                               error, capacity) != JITKIT_OK ||
        jitkit_add_host_symbol(lane->engine, "memcmp", (void *)&memcmp,
                               error, capacity) != JITKIT_OK ||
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
      return 0;
  }
  LLVMContextRef context = LLVMContextCreate();
  const char *problem = NULL;
  LLVMModuleRef module = aigen_rel_codegen_join_probe(
      plan, node_index, context, &problem);
  if (!module) {
    lane_error(error, capacity, problem ? problem : "rel codegen failed");
    LLVMContextDispose(context);
    return 0;
  }
  jitkit_status status =
      jitkit_add_module(lane->engine, module, error, capacity);
  LLVMDisposeModule(module);
  LLVMContextDispose(context);
  if (status != JITKIT_OK)
    return 0;
  char name[48];
  void *entry = NULL;
  snprintf(name, sizeof name, "rel_join_probe_%u", node_index);
  if (jitkit_lookup(lane->engine, name, &entry, error, capacity) !=
      JITKIT_OK)
    return 0;
  lane->join_probe[node_index] = (aigen_rel_kernel_fn)entry;
  return 1;
}

static int lane_join_2key_host_supported(const aigen_rel_plan *plan,
                                        uint32_t node_index) {
  if (!plan || node_index >= plan->node_count)
    return 0;
  const aigen_rel_node *node = &plan->node[node_index];
  if (node->kind != AIGEN_REL_NODE_JOIN ||
      node->u.join.kind != AIGEN_REL_JOIN_INNER ||
      node->u.join.key_count != 2u ||
      node->u.join.left >= plan->node_count ||
      node->u.join.right >= plan->node_count)
    return 0;
  const aigen_rel_node *left = &plan->node[node->u.join.left];
  const aigen_rel_node *right = &plan->node[node->u.join.right];
  if (right->kind == AIGEN_REL_NODE_FILTER)
    return 0;
  for (uint32_t k = 0; k < 2u; ++k) {
    uint32_t le = node->u.join.left_key[k];
    uint32_t re = node->u.join.right_key[k];
    if (le >= plan->expr_count || re >= plan->expr_count)
      return 0;
    const aigen_rel_expr *lx = &plan->expr[le];
    const aigen_rel_expr *rx = &plan->expr[re];
    if (lx->kind != AIGEN_REL_EXPR_COLUMN ||
        rx->kind != AIGEN_REL_EXPR_COLUMN ||
        lx->column >= left->out_count || rx->column >= right->out_count)
      return 0;
    aigen_rel_type lt = left->out_types[lx->column];
    aigen_rel_type rt = right->out_types[rx->column];
    if (lt != rt ||
        (lt != AIGEN_REL_TYPE_I32 && lt != AIGEN_REL_TYPE_DATE))
      return 0;
  }
  for (uint32_t c = 0; c < node->out_count; ++c) {
    uint32_t side = node->u.join.out_side[c];
    uint32_t col = node->u.join.out_column[c];
    const aigen_rel_node *src = side == 0 ? left : right;
    if (col >= src->out_count ||
        src->out_types[col] == AIGEN_REL_TYPE_STR)
      return 0;
  }
  return 1;
}

static int lane_join_2key_host(const aigen_rel_plan *plan,
                               const aigen_rel_node *node,
                               const aigen_rel_table *left,
                               const aigen_rel_table *right,
                               aigen_rel_table *output,
                               aigen_rel_node_profile *profile,
                               char *error, size_t capacity) {
  uint32_t lcol[2];
  uint32_t rcol[2];
  for (uint32_t k = 0; k < 2u; ++k) {
    lcol[k] = plan->expr[node->u.join.left_key[k]].column;
    rcol[k] = plan->expr[node->u.join.right_key[k]].column;
  }
  uint64_t cap = 16u;
  while (cap < right->rows * 2u + 1u)
    cap <<= 1;
  uint32_t *slots = calloc((size_t)cap, sizeof(*slots));
  uint32_t *next = right->rows ? malloc((size_t)right->rows * sizeof(*next))
                               : NULL;
  if (!slots || (right->rows && !next)) {
    free(slots);
    free(next);
    return 0;
  }
  const int32_t *r0 = (const int32_t *)right->data[rcol[0]];
  const int32_t *r1 = (const int32_t *)right->data[rcol[1]];
  const int32_t *l0 = (const int32_t *)left->data[lcol[0]];
  const int32_t *l1 = (const int32_t *)left->data[lcol[1]];
  uint64_t mask = cap - 1u;
  uint64_t max_chain = 0;
  for (uint64_t row = 0; row < right->rows; ++row) {
    uint64_t physical = right->selection ? right->selection[row] : row;
    uint64_t hash = ((uint64_t)(uint32_t)r0[physical] *
                     0x9e3779b97f4a7c15ull) ^
                    (uint64_t)(uint32_t)r1[physical];
    hash ^= hash >> 29;
    hash *= 0xbf58476d1ce4e5b9ull;
    hash ^= hash >> 31;
    uint64_t slot = hash & mask;
    next[row] = slots[slot];
    slots[slot] = (uint32_t)(row + 1u);
  }
  for (uint64_t slot = 0; slot < cap; ++slot) {
    uint64_t len = 0;
    uint32_t entry = slots[slot];
    while (entry) {
      len++;
      entry = next[entry - 1u];
    }
    if (len > max_chain)
      max_chain = len;
  }
  uint64_t out_capacity = left->rows * (max_chain ? max_chain : 1u);
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  for (uint32_t c = 0; c < node->out_count; ++c) {
    uint32_t side = node->u.join.out_side[c];
    uint32_t col = node->u.join.out_column[c];
    const aigen_rel_table *src = side == 0 ? left : right;
    bases[c] = src->base[col] ? src->base[col] : "";
  }
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             out_capacity, bases, error, capacity)) {
    free(slots);
    free(next);
    return 0;
  }
  uint64_t out_row = 0;
  for (uint64_t row = 0; row < left->rows; ++row) {
    uint64_t physical = left->selection ? left->selection[row] : row;
    uint32_t k0 = (uint32_t)l0[physical];
    uint32_t k1 = (uint32_t)l1[physical];
    uint64_t hash = ((uint64_t)k0 * 0x9e3779b97f4a7c15ull) ^ (uint64_t)k1;
    hash ^= hash >> 29;
    hash *= 0xbf58476d1ce4e5b9ull;
    hash ^= hash >> 31;
    uint32_t entry = slots[hash & mask];
    while (entry) {
      uint64_t build_row = (uint64_t)entry - 1u;
      uint64_t bphys =
          right->selection ? right->selection[build_row] : build_row;
      if ((uint32_t)r0[bphys] == k0 && (uint32_t)r1[bphys] == k1) {
        for (uint32_t c = 0; c < node->out_count; ++c) {
          uint32_t side = node->u.join.out_side[c];
          uint32_t col = node->u.join.out_column[c];
          const aigen_rel_table *src = side == 0 ? left : right;
          uint64_t srow = side == 0 ? physical : bphys;
          size_t width = aigen_rel_type_width(src->types[col]);
          memcpy((char *)output->data[c] + out_row * width,
                 (const char *)src->data[col] + srow * width, width);
        }
        out_row++;
      }
      entry = next[entry - 1u];
    }
  }
  free(slots);
  free(next);
  output->rows = out_row;
  if (profile) {
    profile->join_host_probe = 1;
    profile->buckets = cap;
  }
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
  if (lane_join_2key_host_supported(plan, node_index) &&
      !lane->join_build[node_index] && !lane->join_probe[node_index]) {
    int two_key = lane_join_2key_host(plan, node, left, right,
                                      &state->table[node_index], profile,
                                      error, capacity);
    if (two_key > 0)
      state->table_owned[node_index] = 1;
    return two_key;
  }
  int host_only = aigen_rel_join_host_only(plan, node_index);
  int direct = lane_join_direct(plan, node, left, right, host_only,
                                &state->table[node_index], profile, error,
                                capacity);
  if (direct < 0)
    return 0;
  if (direct > 0) {
    state->table_owned[node_index] = 1;
    return 1;
  }
  int merged = lane_join_sorted_merge(plan, node, left, right,
                                      &state->table[node_index], profile, error,
                                      capacity);
  if (merged < 0)
    return 0;
  if (merged > 0) {
    state->table_owned[node_index] = 1;
    return 1;
  }
  aigen_rel_table compact_build;
  memset(&compact_build, 0, sizeof(compact_build));
  int compact_used = 0;
  lane_join_hash hash;
  memset(&hash, 0, sizeof(hash));
  int hash_built = 0;
  int ok = 0;
  if (!lane_join_prefilter_build(plan, node, left, right, &compact_build,
                                 &compact_used, error, capacity))
    goto done;
  const aigen_rel_table *build_table = compact_used ? &compact_build : right;
  if (profile && compact_used) {
    profile->build_rows = build_table->rows;
    profile->join_prefilter = 1;
    profile->join_prefilter_saved_rows = right->rows - build_table->rows;
  }
  if (!lane_join_hash_build(lane, plan, node_index, build_table, left->rows,
                            &hash, error, capacity))
    goto done;
  hash_built = 1;
  if (profile)
    profile->buckets = hash.capacity;
  uint64_t out_capacity = 0;
  if (node->u.join.kind == AIGEN_REL_JOIN_INNER ||
      node->u.join.kind == AIGEN_REL_JOIN_LEFT) {
    uint64_t fanout = hash.max_chain ? hash.max_chain : 1u;
    if (left->rows > UINT64_MAX / fanout) {
      lane_error(error, capacity, "rel lane: join output overflow");
      goto done;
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
      const aigen_rel_table *source = side == 0 ? left : build_table;
      bases[c] = source->base[source_col] ? source->base[source_col] : "";
    }
  } else {
    for (uint32_t c = 0; c < node->out_count; ++c)
      bases[c] = left->base[c];
  }
  aigen_rel_table *output = &state->table[node_index];
  if (!aigen_rel_table_alloc(output, node->out_types, node->out_count,
                             out_capacity, bases, error, capacity))
    goto done;
  state->table_owned[node_index] = 1;
  aigen_rel_io io;
  memset(&io, 0, sizeof(io));
  io.in_rows = left->rows;
  io.build_rows = build_table->rows;
  io.in_sel = left->selection;
  io.build_sel = build_table->selection;
  for (uint32_t c = 0; c < left->column_count; ++c) {
    io.in_col[c] = left->data[c];
    io.in_base[c] = left->base[c];
  }
  for (uint32_t c = 0; c < build_table->column_count; ++c) {
    io.build_col[c] = build_table->data[c];
    io.build_base[c] = build_table->base[c];
  }
  for (uint32_t c = 0; c < node->out_count; ++c)
    io.out_col[c] = output->data[c];
  io.hash_slots = hash.slots;
  io.build_next = hash.next;
  io.hash_mask = hash.capacity - 1u;
  io.join_filter = hash.filter;
  io.join_filter_word_mask = hash.filter_word_mask;
  io.out_rows = 0;
  int host_probe = 0;
  const lane_host_join *host_join =
      (const lane_host_join *)lane->host_probe[node_index];
  int use_host = host_join != NULL &&
                 (host_join->kind == AIGEN_REL_JOIN_LEFT
                      ? !io.join_filter
                      : lane_host_join_admit_sample(host_join, &io));
  if (use_host) {
    if (host_join->kind == AIGEN_REL_JOIN_INNER)
      lane_host_join_apply(host_join, &io);
    else if (host_join->kind == AIGEN_REL_JOIN_LEFT)
      lane_host_join_apply_left(host_join, &io);
    else
      lane_host_join_apply_semi(host_join, &io);
    host_probe = 1;
  } else {
    if (!lane_join_probe_ensure(lane, plan, node_index, error, capacity))
      goto done;
    lane->join_probe[node_index](&io);
  }
  if (profile && host_probe)
    profile->join_host_probe = 1;
  if (io.out_rows > out_capacity) {
    lane_error(error, capacity, "rel lane: join exceeded output capacity");
    goto done;
  }
  output->rows = io.out_rows;
  ok = 1;
done:
  if (hash_built)
    lane_join_hash_free(&hash);
  if (compact_used)
    aigen_rel_table_release(&compact_build, right->column_count);
  return ok;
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

static int lane_group_host_type(aigen_rel_type type, int allow_string) {
  if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_I64 ||
      type == AIGEN_REL_TYPE_DATE || type == AIGEN_REL_TYPE_DEC2 ||
      type == AIGEN_REL_TYPE_DEC4 || type == AIGEN_REL_TYPE_DEC6)
    return 1;
  return allow_string && type == AIGEN_REL_TYPE_STR;
}

static int lane_host_numeric_type(aigen_rel_type type, uint8_t *wide) {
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

typedef enum {
  LANE_HOST_GEXPR_COLUMN = 0,
  LANE_HOST_GEXPR_CONST,
  LANE_HOST_GEXPR_PROD,
  LANE_HOST_GEXPR_DIFF_MUL,
  LANE_HOST_GEXPR_STR_OR_EQ,
  LANE_HOST_GEXPR_LIKE_MUL
} lane_host_gexpr_kind;

typedef struct {
  uint8_t kind;
  uint8_t wide_a;
  uint8_t wide_b;
  uint8_t reserved;
  uint32_t col_a;
  uint32_t col_b;
  int64_t k1;
  uint8_t bool_negate;
  uint8_t str_count;
  const char *str_text[4];
  uint32_t str_length[4];
  uint8_t like_inner_kind;
  uint32_t like_column;
  const char *like_pattern;
  uint32_t like_pattern_length;
  aigen_rel_like_program like_program;
} lane_host_gexpr;

static int lane_host_gexpr_column(const aigen_rel_plan *plan,
                                  const aigen_rel_type *input_types,
                                  uint32_t input_count, uint32_t index,
                                  uint32_t *column, uint8_t *wide) {
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind != AIGEN_REL_EXPR_COLUMN || expr->column >= input_count)
    return 0;
  if (!lane_host_numeric_type(input_types[expr->column], wide))
    return 0;
  *column = expr->column;
  return 1;
}

static int lane_host_gexpr_const(const aigen_rel_plan *plan, uint32_t index,
                                 int64_t *value) {
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind != AIGEN_REL_EXPR_CONST_I64)
    return 0;
  *value = expr->value;
  return 1;
}

static int lane_host_gexpr_sub_const_column(const aigen_rel_plan *plan,
                                            const aigen_rel_type *input_types,
                                            uint32_t input_count,
                                            uint32_t index, uint32_t *column,
                                            uint8_t *wide, int64_t *constant) {
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind != AIGEN_REL_EXPR_SUB)
    return 0;
  int64_t value = 0;
  if (!lane_host_gexpr_const(plan, expr->left, &value))
    return 0;
  uint8_t col_wide = 0;
  uint32_t col = 0;
  if (!lane_host_gexpr_column(plan, input_types, input_count, expr->right,
                              &col, &col_wide))
    return 0;
  *column = col;
  *wide = col_wide;
  *constant = value;
  return 1;
}

static int lane_host_gexpr_str_eq_leaf(const aigen_rel_plan *plan,
                                       const aigen_rel_type *input_types,
                                       uint32_t input_count, uint32_t index,
                                       lane_host_gexpr *out) {
  if (index >= plan->expr_count || out->str_count >= 4u)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind == AIGEN_REL_EXPR_OR)
    return lane_host_gexpr_str_eq_leaf(plan, input_types, input_count,
                                       expr->left, out) &&
           lane_host_gexpr_str_eq_leaf(plan, input_types, input_count,
                                       expr->right, out);
  if (expr->kind != AIGEN_REL_EXPR_EQ)
    return 0;
  const aigen_rel_expr *left = &plan->expr[expr->left];
  const aigen_rel_expr *right = &plan->expr[expr->right];
  const aigen_rel_expr *col_expr = NULL;
  const aigen_rel_expr *str_expr = NULL;
  if (left->kind == AIGEN_REL_EXPR_COLUMN &&
      right->kind == AIGEN_REL_EXPR_CONST_STR) {
    col_expr = left;
    str_expr = right;
  } else if (right->kind == AIGEN_REL_EXPR_COLUMN &&
             left->kind == AIGEN_REL_EXPR_CONST_STR) {
    col_expr = right;
    str_expr = left;
  } else {
    return 0;
  }
  if (col_expr->column >= input_count ||
      input_types[col_expr->column] != AIGEN_REL_TYPE_STR)
    return 0;
  if (out->str_count == 0)
    out->col_a = col_expr->column;
  else if (out->col_a != col_expr->column)
    return 0;
  uint32_t slot = out->str_count++;
  out->str_text[slot] = str_expr->text;
  out->str_length[slot] = str_expr->text_length;
  return 1;
}

static int lane_host_gexpr_like_leaf(const aigen_rel_plan *plan,
                                     const aigen_rel_type *input_types,
                                     uint32_t input_count, uint32_t index,
                                     uint32_t *column, const char **pattern,
                                     uint32_t *length) {
  if (index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[index];
  if (expr->kind != AIGEN_REL_EXPR_STR_LIKE ||
      expr->left >= plan->expr_count || expr->right >= plan->expr_count)
    return 0;
  const aigen_rel_expr *col = &plan->expr[expr->left];
  const aigen_rel_expr *lit = &plan->expr[expr->right];
  if (col->kind != AIGEN_REL_EXPR_COLUMN || col->column >= input_count ||
      input_types[col->column] != AIGEN_REL_TYPE_STR ||
      lit->kind != AIGEN_REL_EXPR_CONST_STR)
    return 0;
  *column = col->column;
  *pattern = lit->text ? lit->text : "";
  *length = lit->text_length;
  return 1;
}

static int lane_host_gexpr_compile(const aigen_rel_plan *plan,
                                   const aigen_rel_type *input_types,
                                   uint32_t input_count, uint32_t index,
                                   lane_host_gexpr *out) {
  memset(out, 0, sizeof(*out));
  if (index < plan->expr_count) {
    const aigen_rel_expr *root = &plan->expr[index];
    if (root->kind == AIGEN_REL_EXPR_OR || root->kind == AIGEN_REL_EXPR_NOT ||
        root->kind == AIGEN_REL_EXPR_EQ) {
      lane_host_gexpr tmp;
      memset(&tmp, 0, sizeof(tmp));
      uint32_t child = index;
      if (root->kind == AIGEN_REL_EXPR_NOT) {
        tmp.bool_negate = 1;
        child = root->left;
      }
      if (lane_host_gexpr_str_eq_leaf(plan, input_types, input_count, child,
                                      &tmp)) {
        tmp.kind = LANE_HOST_GEXPR_STR_OR_EQ;
        *out = tmp;
        return 1;
      }
    }
  }
  if (index < plan->expr_count &&
      plan->expr[index].kind == AIGEN_REL_EXPR_MUL) {
    const aigen_rel_expr *mul = &plan->expr[index];
    for (int side = 0; side < 2; ++side) {
      uint32_t like_idx = side == 0 ? mul->left : mul->right;
      uint32_t other_idx = side == 0 ? mul->right : mul->left;
      uint32_t like_col = 0, like_len = 0;
      const char *like_text = NULL;
      if (!lane_host_gexpr_like_leaf(plan, input_types, input_count, like_idx,
                                     &like_col, &like_text, &like_len))
        continue;
      lane_host_gexpr inner;
      if (!lane_host_gexpr_compile(plan, input_types, input_count,
                                   other_idx, &inner))
        return 0;
      if (inner.kind != LANE_HOST_GEXPR_COLUMN &&
          inner.kind != LANE_HOST_GEXPR_CONST &&
          inner.kind != LANE_HOST_GEXPR_PROD &&
          inner.kind != LANE_HOST_GEXPR_DIFF_MUL)
        continue;
      *out = inner;
      out->like_inner_kind = inner.kind;
      out->kind = LANE_HOST_GEXPR_LIKE_MUL;
      out->like_column = like_col;
      out->like_pattern = like_text;
      out->like_pattern_length = like_len;
      aigen_rel_like_compile_pattern(like_text, like_len, &out->like_program);
      return 1;
    }
  }
  uint8_t wide = 0;
  uint32_t col = 0;
  if (lane_host_gexpr_column(plan, input_types, input_count, index, &col,
                             &wide)) {
    out->kind = LANE_HOST_GEXPR_COLUMN;
    out->col_a = col;
    out->wide_a = wide;
    return 1;
  }
  int64_t constant = 0;
  if (lane_host_gexpr_const(plan, index, &constant)) {
    out->kind = LANE_HOST_GEXPR_CONST;
    out->k1 = constant;
    return 1;
  }
  if (index >= plan->expr_count || plan->expr[index].kind != AIGEN_REL_EXPR_MUL)
    return 0;
  const aigen_rel_expr *mul = &plan->expr[index];
  uint32_t left_col = 0, right_col = 0;
  uint8_t left_wide = 0, right_wide = 0;
  if (lane_host_gexpr_column(plan, input_types, input_count, mul->left,
                             &left_col, &left_wide) &&
      lane_host_gexpr_column(plan, input_types, input_count, mul->right,
                             &right_col, &right_wide)) {
    out->kind = LANE_HOST_GEXPR_PROD;
    out->col_a = left_col;
    out->wide_a = left_wide;
    out->col_b = right_col;
    out->wide_b = right_wide;
    return 1;
  }
  uint32_t sub_col = 0;
  uint8_t sub_wide = 0;
  int64_t sub_const = 0;
  if (lane_host_gexpr_column(plan, input_types, input_count, mul->left,
                             &left_col, &left_wide) &&
      lane_host_gexpr_sub_const_column(plan, input_types, input_count,
                                       mul->right, &sub_col, &sub_wide,
                                       &sub_const)) {
    out->kind = LANE_HOST_GEXPR_DIFF_MUL;
    out->col_a = left_col;
    out->wide_a = left_wide;
    out->col_b = sub_col;
    out->wide_b = sub_wide;
    out->k1 = sub_const;
    return 1;
  }
  if (lane_host_gexpr_column(plan, input_types, input_count, mul->right,
                             &left_col, &left_wide) &&
      lane_host_gexpr_sub_const_column(plan, input_types, input_count,
                                       mul->left, &sub_col, &sub_wide,
                                       &sub_const)) {
    out->kind = LANE_HOST_GEXPR_DIFF_MUL;
    out->col_a = left_col;
    out->wide_a = left_wide;
    out->col_b = sub_col;
    out->wide_b = sub_wide;
    out->k1 = sub_const;
    return 1;
  }
  return 0;
}

static inline int64_t lane_host_gexpr_eval(
    const lane_host_gexpr *expr, const void *const *in_data, uint64_t row) {
  if (expr->kind == LANE_HOST_GEXPR_CONST)
    return expr->k1;
  int64_t a = expr->wide_a
                  ? ((const int64_t *)in_data[expr->col_a])[row]
                  : (int64_t)((const int32_t *)in_data[expr->col_a])[row];
  if (expr->kind == LANE_HOST_GEXPR_COLUMN)
    return a;
  int64_t b = expr->wide_b
                  ? ((const int64_t *)in_data[expr->col_b])[row]
                  : (int64_t)((const int32_t *)in_data[expr->col_b])[row];
  if (expr->kind == LANE_HOST_GEXPR_PROD)
    return (int64_t)((uint64_t)a * (uint64_t)b);
  int64_t diff = (int64_t)((uint64_t)expr->k1 - (uint64_t)b);
  return (int64_t)((uint64_t)a * (uint64_t)diff);
}

static inline int64_t lane_host_gexpr_eval_str(
    const lane_host_gexpr *expr, const void *const *in_data,
    const char *const *in_base, uint64_t row) {
  aigen_raw_slice slice = ((const aigen_raw_slice *)in_data[expr->col_a])[row];
  const char *text = in_base[expr->col_a] + slice.offset;
  int matched = 0;
  for (uint32_t index = 0; index < expr->str_count; ++index) {
    if (slice.length == expr->str_length[index] &&
        (slice.length == 0 ||
         memcmp(text, expr->str_text[index], slice.length) == 0)) {
      matched = 1;
      break;
    }
  }
  return (int64_t)(matched ^ (int)expr->bool_negate);
}

/* Column-key groups with numeric host types route to typed host kernels:
 * multi-key and string groups use the generic host hash/sorted loops, while
 * single numeric keys use dense-direct, sorted or hash single-key kernels.
 * Expression aggregates and unsupported result widths keep generated code. */
int aigen_rel_group_host_only(const aigen_rel_plan *plan,
                              uint32_t node_index) {
  if (!plan || node_index >= plan->node_count)
    return 0;
  const aigen_rel_node *node = &plan->node[node_index];
  if (node->kind != AIGEN_REL_NODE_GROUP)
    return 0;
  uint32_t input_index = node->u.group.input;
  if (input_index >= plan->node_count)
    return 0;
  const aigen_rel_node *input = &plan->node[input_index];
  for (uint32_t k = 0; k < node->u.group.group_count; ++k) {
    uint32_t key_expr = node->u.group.group_key[k];
    if (key_expr >= plan->expr_count)
      return 0;
    const aigen_rel_expr *expr = &plan->expr[key_expr];
    if (expr->kind == AIGEN_REL_EXPR_CONST_I64) {
      if (!lane_group_host_type(node->out_types[k], 0))
        return 0;
      continue;
    }
    if (expr->kind != AIGEN_REL_EXPR_COLUMN ||
        expr->column >= input->out_count)
      return 0;
    if (!lane_group_host_type(input->out_types[expr->column], 1))
      return 0;
  }
  int has_expr_agg = 0;
  int all_str_or_eq = 1;
  for (uint32_t a = 0; a < node->u.group.aggregate_count; ++a) {
    aigen_rel_agg_kind kind = node->u.group.aggregate[a].kind;
    uint32_t output = node->u.group.group_count + a;
    if (output >= node->out_count ||
        !lane_group_host_type(node->out_types[output], 0))
      return 0;
    if (kind == AIGEN_REL_AGG_COUNT)
      continue;
    if (kind != AIGEN_REL_AGG_SUM && kind != AIGEN_REL_AGG_MIN &&
        kind != AIGEN_REL_AGG_MAX)
      return 0;
    uint32_t arg_expr = node->u.group.aggregate[a].expr;
    lane_host_gexpr compiled;
    if (!lane_host_gexpr_compile(plan, input->out_types, input->out_count,
                                 arg_expr, &compiled))
      return 0;
    if (compiled.kind != LANE_HOST_GEXPR_COLUMN)
      has_expr_agg = 1;
    if (compiled.kind != LANE_HOST_GEXPR_STR_OR_EQ)
      all_str_or_eq = 0;
  }
  if (has_expr_agg && node->u.group.group_count != 0) {
    if (node->u.group.group_count != 1u ||
        node->u.group.aggregate_count == 0)
      return 0;
    uint32_t key_expr = node->u.group.group_key[0];
    if (key_expr >= plan->expr_count ||
        plan->expr[key_expr].kind != AIGEN_REL_EXPR_COLUMN)
      return 0;
    uint32_t key_column = plan->expr[key_expr].column;
    if (key_column >= input->out_count)
      return 0;
    if (input->out_types[key_column] == AIGEN_REL_TYPE_STR) {
      if (node->u.group.aggregate_count > 2u || !all_str_or_eq)
        return 0;
    } else if (node->u.group.aggregate_count != 1u) {
      return 0;
    }
  }
  return 1;
}

static inline uint64_t lane_group_fast_str_hash(const char *data,
                                                 uint32_t length) {
  uint64_t hash = 0x9e3779b97f4a7c15ull ^ (uint64_t)length;
  if (length == 8u) {
    uint64_t word = 0;
    memcpy(&word, data, sizeof(word));
    hash ^= word;
    hash *= 0xbf58476d1ce4e5b9ull;
    hash ^= hash >> 29;
    return hash * 0x94d049bb133111ebull;
  }
  if (length >= 8u) {
    uint64_t first = 0;
    uint64_t last = 0;
    memcpy(&first, data, sizeof(first));
    memcpy(&last, data + length - sizeof(last), sizeof(last));
    hash ^= first;
    hash *= 0xbf58476d1ce4e5b9ull;
    hash ^= last;
  } else if (length >= 4u) {
    uint32_t first = 0;
    uint32_t last = 0;
    memcpy(&first, data, sizeof(first));
    memcpy(&last, data + length - sizeof(last), sizeof(last));
    hash ^= (uint64_t)first | ((uint64_t)last << 32);
  } else {
    for (uint32_t index = 0; index < length; ++index)
      hash = (hash ^ (unsigned char)data[index]) * 0x100000001b3ull;
  }
  return hash * 0x94d049bb133111ebull;
}

static inline int lane_group_fast_two_strings_i32(
    const aigen_rel_plan *plan, const aigen_rel_node *node,
    const aigen_rel_type *input_types, const void *const *in_data,
    const char *const *in_base, const uint64_t *selection, uint64_t rows,
    aigen_rel_table *output, uint32_t *slots, uint64_t hash_capacity,
    uint64_t *groups_io, int *matched_out) {
  uint32_t key_columns[4];
  for (uint32_t k = 0; k < 4u; ++k) {
    uint32_t key_expr = node->u.group.group_key[k];
    if (key_expr >= plan->expr_count ||
        plan->expr[key_expr].kind != AIGEN_REL_EXPR_COLUMN)
      return 0;
    key_columns[k] = plan->expr[key_expr].column;
  }
  uint32_t str0_column = key_columns[0];
  uint32_t str1_column = key_columns[1];
  uint32_t int_column = key_columns[2];
  uint32_t int2_column = key_columns[3];
  if (input_types[str0_column] != AIGEN_REL_TYPE_STR ||
      input_types[str1_column] != AIGEN_REL_TYPE_STR ||
      (input_types[int_column] != AIGEN_REL_TYPE_I32 &&
       input_types[int_column] != AIGEN_REL_TYPE_DATE) ||
      (input_types[int2_column] != AIGEN_REL_TYPE_I32 &&
       input_types[int2_column] != AIGEN_REL_TYPE_DATE) ||
      (output->types[2] != AIGEN_REL_TYPE_I32 &&
       output->types[2] != AIGEN_REL_TYPE_DATE) ||
      (output->types[3] != AIGEN_REL_TYPE_I32 &&
       output->types[3] != AIGEN_REL_TYPE_DATE))
    return 0;
  const aigen_raw_slice *str0 =
      (const aigen_raw_slice *)in_data[str0_column];
  const aigen_raw_slice *str1 =
      (const aigen_raw_slice *)in_data[str1_column];
  const int32_t *ints = (const int32_t *)in_data[int_column];
  const int32_t *ints2 = (const int32_t *)in_data[int2_column];
  const char *base0 = in_base[str0_column];
  const char *base1 = in_base[str1_column];
  if (!str0 || !str1 || !ints || !ints2 || !base0 || !base1)
    return 0;
  aigen_raw_slice *out0 = (aigen_raw_slice *)output->data[0];
  aigen_raw_slice *out1 = (aigen_raw_slice *)output->data[1];
  int32_t *out_int = (int32_t *)output->data[2];
  int32_t *out_int2 = (int32_t *)output->data[3];
  const char *out_base0 = output->base[0] ? output->base[0] : base0;
  const char *out_base1 = output->base[1] ? output->base[1] : base1;
  uint64_t groups = *groups_io;
  uint64_t hash_mask = hash_capacity ? hash_capacity - 1u : 0;
  if (rows > 0xFFFFFEu)
    return 0;
  if (rows > 0) {
    uint64_t physical = selection ? selection[0] : 0;
    aigen_raw_slice slice0 = str0[physical];
    aigen_raw_slice slice1 = str1[physical];
    const char *text0 = base0 + slice0.offset;
    const char *text1 = base1 + slice1.offset;
    int32_t value = ints[physical];
    int32_t value2 = ints2[physical];
    uint64_t slice0_word = 0;
    uint64_t slice1_word = 0;
    memcpy(&slice0_word, &slice0, sizeof(slice0_word));
    memcpy(&slice1_word, &slice1, sizeof(slice1_word));
    uint64_t hash0 = lane_group_fast_str_hash(text0, slice0.length);
    uint64_t hash1 = lane_group_fast_str_hash(text1, slice1.length);
    uint64_t hash = hash0 ^ (hash1 * 0x9e3779b97f4a7c15ull);
    hash ^= (uint64_t)(uint32_t)value * 0xbf58476d1ce4e5b9ull;
    hash ^= (uint64_t)(uint32_t)value2 * 0x94d049bb133111ebull;
    hash ^= hash >> 30;
    hash *= 0xbf58476d1ce4e5b9ull;
    hash ^= hash >> 27;
    hash *= 0x94d049bb133111ebull;
    hash ^= hash >> 31;
    __builtin_prefetch(&slots[hash & hash_mask], 1, 3);
    for (uint64_t ahead = 1u; ahead < 3u && ahead < rows; ++ahead) {
      uint64_t lookahead = selection ? selection[ahead] : ahead;
      __builtin_prefetch(base0 + str0[lookahead].offset, 0, 3);
      __builtin_prefetch(base1 + str1[lookahead].offset, 0, 3);
    }
    for (uint64_t row = 0; row < rows; ++row) {
      aigen_raw_slice next0 = slice0, next1 = slice1;
      const char *next_text0 = text0, *next_text1 = text1;
      int32_t next_value = value, next_value2 = value2;
      uint64_t next_hash = hash;
      uint64_t next_hash0 = hash0;
      uint64_t next_hash1 = hash1;
      uint64_t next_slice0_word = slice0_word;
      uint64_t next_slice1_word = slice1_word;
      if (row + 3u < rows) {
        uint64_t lookahead = selection ? selection[row + 3u] : row + 3u;
        __builtin_prefetch(base0 + str0[lookahead].offset, 0, 3);
        __builtin_prefetch(base1 + str1[lookahead].offset, 0, 3);
      }
      if (row + 1u < rows) {
        uint64_t next_physical = selection ? selection[row + 1u] : row + 1u;
        next0 = str0[next_physical];
        next1 = str1[next_physical];
        next_text0 = base0 + next0.offset;
        next_text1 = base1 + next1.offset;
        next_value = ints[next_physical];
        next_value2 = ints2[next_physical];
        memcpy(&next_slice0_word, &next0, sizeof(next_slice0_word));
        memcpy(&next_slice1_word, &next1, sizeof(next_slice1_word));
        if (next_slice0_word != slice0_word)
          next_hash0 = lane_group_fast_str_hash(next_text0, next0.length);
        if (next_slice1_word != slice1_word)
          next_hash1 = lane_group_fast_str_hash(next_text1, next1.length);
        next_hash = next_hash0 ^ (next_hash1 * 0x9e3779b97f4a7c15ull);
        next_hash ^= (uint64_t)(uint32_t)next_value * 0xbf58476d1ce4e5b9ull;
        next_hash ^= (uint64_t)(uint32_t)next_value2 * 0x94d049bb133111ebull;
        next_hash ^= next_hash >> 30;
        next_hash *= 0xbf58476d1ce4e5b9ull;
        next_hash ^= next_hash >> 27;
        next_hash *= 0x94d049bb133111ebull;
        next_hash ^= next_hash >> 31;
        __builtin_prefetch(&slots[next_hash & hash_mask], 1, 3);
      }
      uint64_t slot = hash & hash_mask;
      uint32_t tag = (uint32_t)(hash >> 32) & 0xFFu;
      uint32_t entry = 0;
      uint32_t group_id = 0;
      for (;;) {
        entry = slots[slot];
        if (entry == 0)
          break;
        if ((entry >> 24) == tag) {
          group_id = (entry & 0xFFFFFFu) - 1u;
          if (out_int[group_id] == value && out_int2[group_id] == value2) {
            aigen_raw_slice stored0 = out0[group_id];
            aigen_raw_slice stored1 = out1[group_id];
            if (stored0.length == slice0.length &&
                stored1.length == slice1.length &&
                lane_key_equal_inline(text0, slice0.length,
                                      out_base0 + stored0.offset,
                                      stored0.length) &&
                lane_key_equal_inline(text1, slice1.length,
                                      out_base1 + stored1.offset,
                                      stored1.length))
              break;
          }
        }
        slot = (slot + 1u) & hash_mask;
      }
      if (entry == 0) {
        if (groups >= output->capacity)
          return -1;
        group_id = (uint32_t)groups++;
        slots[slot] = (tag << 24) | (group_id + 1u);
        out0[group_id] = slice0;
        out1[group_id] = slice1;
        out_int[group_id] = value;
        out_int2[group_id] = value2;
      }
      slice0 = next0;
      slice1 = next1;
      text0 = next_text0;
      text1 = next_text1;
      value = next_value;
      value2 = next_value2;
      hash = next_hash;
      hash0 = next_hash0;
      hash1 = next_hash1;
      slice0_word = next_slice0_word;
      slice1_word = next_slice1_word;
    }
  }
  *groups_io = groups;
  output->rows = groups;
  if (matched_out)
    *matched_out = 1;
  return 1;
}

#define LANE_GROUP_COUNT_CACHE 131072u
#define LANE_GROUP_COUNT_CACHE_BYTES 36u

typedef struct {
  uint32_t tag;
  uint32_t group_plus1;
} lane_group_count_cache_entry;

typedef struct {
  int32_t value;
  uint8_t len0;
  uint8_t len1;
  uint8_t valid;
  uint8_t reserved;
  char bytes[LANE_GROUP_COUNT_CACHE_BYTES];
} lane_group_count_key_copy;

static int lane_group_fast_two_strings_i32_count(
    const aigen_rel_plan *plan, const aigen_rel_node *node,
    const aigen_rel_type *input_types, const void *const *in_data,
    const char *const *in_base, const uint64_t *selection, uint64_t rows,
    aigen_rel_table *output, uint32_t *slots, uint64_t hash_capacity,
    uint64_t *groups_io, int *matched_out) {
  uint32_t key_columns[3];
  for (uint32_t k = 0; k < 3u; ++k) {
    uint32_t key_expr = node->u.group.group_key[k];
    if (key_expr >= plan->expr_count ||
        plan->expr[key_expr].kind != AIGEN_REL_EXPR_COLUMN)
      return 0;
    key_columns[k] = plan->expr[key_expr].column;
  }
  uint32_t str0_column = key_columns[0];
  uint32_t str1_column = key_columns[1];
  uint32_t int_column = key_columns[2];
  if (input_types[str0_column] != AIGEN_REL_TYPE_STR ||
      input_types[str1_column] != AIGEN_REL_TYPE_STR ||
      (input_types[int_column] != AIGEN_REL_TYPE_I32 &&
       input_types[int_column] != AIGEN_REL_TYPE_DATE) ||
      output->types[0] != AIGEN_REL_TYPE_STR ||
      output->types[1] != AIGEN_REL_TYPE_STR ||
      (output->types[2] != AIGEN_REL_TYPE_I32 &&
       output->types[2] != AIGEN_REL_TYPE_DATE) ||
      (output->types[3] != AIGEN_REL_TYPE_I64 &&
       output->types[3] != AIGEN_REL_TYPE_I32))
    return 0;
  const aigen_raw_slice *str0 =
      (const aigen_raw_slice *)in_data[str0_column];
  const aigen_raw_slice *str1 =
      (const aigen_raw_slice *)in_data[str1_column];
  const int32_t *ints = (const int32_t *)in_data[int_column];
  const char *base0 = in_base[str0_column];
  const char *base1 = in_base[str1_column];
  if (!str0 || !str1 || !ints || !base0 || !base1)
    return 0;
  uint32_t cache_entries = 4096u;
  uint64_t cache_target = rows / 2u;
  while (cache_entries < LANE_GROUP_COUNT_CACHE &&
         cache_entries < cache_target)
    cache_entries <<= 1;
  lane_group_count_cache_entry *cache =
      calloc(cache_entries, sizeof(*cache));
  if (!cache)
    return 0;
  uint32_t copy_capacity = 1024u;
  lane_group_count_key_copy *copies =
      malloc((size_t)copy_capacity * sizeof(*copies));
  if (!copies) {
    free(cache);
    return 0;
  }
  int cache_enabled = *groups_io == 0;
  *matched_out = 1;
  aigen_raw_slice *out0 = (aigen_raw_slice *)output->data[0];
  aigen_raw_slice *out1 = (aigen_raw_slice *)output->data[1];
  int32_t *out_int = (int32_t *)output->data[2];
  int count_i32 = output->types[3] == AIGEN_REL_TYPE_I32;
  int64_t *out_count64 = count_i32 ? NULL : (int64_t *)output->data[3];
  int32_t *out_count32 = count_i32 ? (int32_t *)output->data[3] : NULL;
  const char *out_base0 = output->base[0] ? output->base[0] : base0;
  const char *out_base1 = output->base[1] ? output->base[1] : base1;
  uint64_t groups = *groups_io;
  uint64_t hash_mask = hash_capacity ? hash_capacity - 1u : 0;
  uint32_t last_group = 0;
  uint64_t last_slice0 = 0, last_slice1 = 0;
  int32_t last_value = 0;
  int last_valid = 0;
  int64_t last_count_acc = 0;
  uint64_t cached_slice0_word = 0;
  uint64_t cached_slice1_word = 0;
  uint64_t cached_hash0 = 0;
  uint64_t cached_hash1 = 0;
  int cached_valid = 0;
  for (uint64_t row = 0; row < rows; ++row) {
    uint64_t physical = selection ? selection[row] : row;
    aigen_raw_slice slice0 = str0[physical];
    aigen_raw_slice slice1 = str1[physical];
    const char *text0 = base0 + slice0.offset;
    const char *text1 = base1 + slice1.offset;
    int32_t value = ints[physical];
    uint64_t slice0_word = 0, slice1_word = 0;
    memcpy(&slice0_word, &slice0, sizeof(slice0_word));
    memcpy(&slice1_word, &slice1, sizeof(slice1_word));
    if (last_valid && last_value == value &&
        last_slice0 == slice0_word && last_slice1 == slice1_word) {
      last_count_acc++;
      continue;
    }
    if (last_valid) {
      if (count_i32)
        out_count32[last_group] += (int32_t)last_count_acc;
      else
        out_count64[last_group] += last_count_acc;
      last_count_acc = 0;
      last_valid = 0;
    }
    if (!cached_valid || cached_slice0_word != slice0_word) {
      cached_hash0 = lane_group_fast_str_hash(text0, slice0.length);
      cached_slice0_word = slice0_word;
    }
    if (!cached_valid || cached_slice1_word != slice1_word) {
      cached_hash1 = lane_group_fast_str_hash(text1, slice1.length);
      cached_slice1_word = slice1_word;
    }
    cached_valid = 1;
    uint64_t hash = cached_hash0 ^ (cached_hash1 * 0x9e3779b97f4a7c15ull);
    hash ^= (uint64_t)(uint32_t)value * 0xbf58476d1ce4e5b9ull;
    hash ^= hash >> 30;
    hash *= 0xbf58476d1ce4e5b9ull;
    hash ^= hash >> 27;
    hash *= 0x94d049bb133111ebull;
    hash ^= hash >> 31;
    lane_group_count_cache_entry *entry =
        &cache[hash & (cache_entries - 1u)];
    uint32_t group_id = 0;
    if (cache_enabled && entry->group_plus1 != 0 &&
        entry->tag == (uint32_t)hash) {
      group_id = entry->group_plus1 - 1u;
      const lane_group_count_key_copy *copy = &copies[group_id];
      if (copy->valid && copy->value == value &&
          copy->len0 == slice0.length && copy->len1 == slice1.length &&
          lane_key_equal_inline(text0, slice0.length, copy->bytes,
                                copy->len0) &&
          lane_key_equal_inline(text1, slice1.length,
                                copy->bytes + copy->len0, copy->len1)) {
        if (count_i32)
          out_count32[group_id] += 1;
        else
          out_count64[group_id] += 1;
        last_group = group_id;
        last_value = value;
        last_slice0 = slice0_word;
        last_slice1 = slice1_word;
        last_valid = 1;
        last_count_acc = 0;
        continue;
      }
    }
    uint64_t slot = hash & hash_mask;
    uint32_t slot_entry = 0;
    int created = 0;
    for (;;) {
      slot_entry = slots[slot];
      if (slot_entry == 0)
        break;
      group_id = slot_entry - 1u;
      if (out_int[group_id] == value &&
          out0[group_id].length == slice0.length &&
          out1[group_id].length == slice1.length &&
          lane_key_equal_inline(text0, slice0.length,
                                out_base0 + out0[group_id].offset,
                                out0[group_id].length) &&
          lane_key_equal_inline(text1, slice1.length,
                                out_base1 + out1[group_id].offset,
                                out1[group_id].length))
        break;
      slot = (slot + 1u) & hash_mask;
    }
    if (slot_entry != 0) {
      if (count_i32)
        out_count32[group_id] += 1;
      else
        out_count64[group_id] += 1;
    } else {
      if (groups >= output->capacity) {
        free(copies);
        free(cache);
        return -1;
      }
      group_id = (uint32_t)groups++;
      created = 1;
      slots[slot] = group_id + 1u;
      out0[group_id] = slice0;
      out1[group_id] = slice1;
      out_int[group_id] = value;
      if (count_i32)
        out_count32[group_id] = 1;
      else
        out_count64[group_id] = 1;
      if (cache_enabled) {
        if ((uint64_t)groups > copy_capacity) {
          uint32_t next_capacity = copy_capacity;
          while ((uint64_t)groups > next_capacity &&
                 next_capacity <= UINT32_MAX / 2u)
            next_capacity <<= 1;
          if ((uint64_t)groups > next_capacity)
            next_capacity = (uint32_t)groups;
          lane_group_count_key_copy *grown =
              realloc(copies, (size_t)next_capacity * sizeof(*copies));
          if (!grown) {
            cache_enabled = 0;
          } else {
            copies = grown;
            copy_capacity = next_capacity;
          }
        }
        if (cache_enabled) {
          lane_group_count_key_copy *copy = &copies[group_id];
          copy->valid = 0;
          copy->value = value;
          copy->len0 = 0;
          copy->len1 = 0;
          if (slice0.length <= 32u && slice1.length <= 32u &&
              (uint32_t)slice0.length + (uint32_t)slice1.length <=
                  LANE_GROUP_COUNT_CACHE_BYTES) {
            copy->len0 = (uint8_t)slice0.length;
            copy->len1 = (uint8_t)slice1.length;
            memcpy(copy->bytes, text0, slice0.length);
            memcpy(copy->bytes + slice0.length, text1, slice1.length);
            copy->valid = 1;
          }
        }
      }
    }
    if (cache_enabled && !created && group_id < groups) {
      lane_group_count_key_copy *copy = &copies[group_id];
      if (copy->valid) {
        entry->tag = (uint32_t)hash;
        entry->group_plus1 = group_id + 1u;
      }
    } else if (cache_enabled && created) {
      const lane_group_count_key_copy *copy = &copies[group_id];
      if (copy->valid) {
        entry->tag = (uint32_t)hash;
        entry->group_plus1 = group_id + 1u;
      }
    }
    last_group = group_id;
    last_value = value;
    last_slice0 = slice0_word;
    last_slice1 = slice1_word;
    last_valid = 1;
    last_count_acc = 0;
  }
  if (last_valid) {
    if (count_i32)
      out_count32[last_group] += (int32_t)last_count_acc;
    else
      out_count64[last_group] += last_count_acc;
  }
  free(copies);
  free(cache);
  *groups_io = groups;
  output->rows = groups;
  return 1;
}

static int lane_host_group_rows(const aigen_rel_plan *plan,
                                const aigen_rel_node *node,
                                const aigen_rel_type *input_types,
                                const void *const *in_data,
                                const char *const *in_base,
                                const uint64_t *selection, uint64_t rows,
                                aigen_rel_table *output, uint32_t *slots,
                                uint64_t hash_capacity, int sorted,
                                uint64_t *groups_io) {
  uint32_t key_count = node->u.group.group_count;
  if (!sorted && rows > 0 && slots && key_count == 4u &&
      node->u.group.aggregate_count == 0) {
    int matched = 0;
    int fast = lane_group_fast_two_strings_i32(
        plan, node, input_types, in_data, in_base, selection, rows, output,
        slots, hash_capacity, groups_io, &matched);
    if (matched)
      return fast;
  }
  if (!sorted && rows > 0 && slots && key_count == 3u &&
      node->u.group.aggregate_count == 1 &&
      node->u.group.aggregate[0].kind == AIGEN_REL_AGG_COUNT) {
    int matched = 0;
    int fast = lane_group_fast_two_strings_i32_count(
        plan, node, input_types, in_data, in_base, selection, rows, output,
        slots, hash_capacity, groups_io, &matched);
    if (matched)
      return fast;
  }
  uint32_t agg_count = node->u.group.aggregate_count;
  const void *key_data[AIGEN_REL_MAX_GROUP_KEYS];
  const char *key_base[AIGEN_REL_MAX_GROUP_KEYS];
  aigen_rel_type key_types[AIGEN_REL_MAX_GROUP_KEYS];
  int key_is_str[AIGEN_REL_MAX_GROUP_KEYS];
  void *out_key_data[AIGEN_REL_MAX_GROUP_KEYS];
  const char *out_key_base[AIGEN_REL_MAX_GROUP_KEYS];
  int out_key_i32[AIGEN_REL_MAX_GROUP_KEYS];
  int key_is_const[AIGEN_REL_MAX_GROUP_KEYS];
  int64_t key_const[AIGEN_REL_MAX_GROUP_KEYS];
  for (uint32_t k = 0; k < key_count; ++k) {
    const aigen_rel_expr *expr = &plan->expr[node->u.group.group_key[k]];
    key_is_const[k] = expr->kind == AIGEN_REL_EXPR_CONST_I64;
    key_const[k] = key_is_const[k] ? expr->value : 0;
    if (key_is_const[k]) {
      key_data[k] = NULL;
      key_base[k] = NULL;
      key_types[k] = AIGEN_REL_TYPE_I64;
      key_is_str[k] = 0;
    } else {
      uint32_t column = expr->column;
      key_data[k] = in_data[column];
      key_base[k] = in_base[column];
      key_types[k] = input_types[column];
      key_is_str[k] = key_types[k] == AIGEN_REL_TYPE_STR;
    }
    out_key_data[k] = output->data[k];
    out_key_base[k] = output->base[k];
    out_key_i32[k] = output->types[k] == AIGEN_REL_TYPE_I32 ||
                     output->types[k] == AIGEN_REL_TYPE_DATE;
  }
  void *agg_output[AIGEN_REL_MAX_AGGS];
  aigen_rel_agg_kind agg_kinds[AIGEN_REL_MAX_AGGS];
  lane_host_gexpr agg_expr[AIGEN_REL_MAX_AGGS];
  int agg_output_i32[AIGEN_REL_MAX_AGGS];
  for (uint32_t a = 0; a < agg_count; ++a) {
    aigen_rel_agg_kind kind = node->u.group.aggregate[a].kind;
    agg_kinds[a] = kind;
    uint32_t column = key_count + a;
    agg_output[a] = output->data[column];
    agg_output_i32[a] = output->types[column] == AIGEN_REL_TYPE_I32 ||
                        output->types[column] == AIGEN_REL_TYPE_DATE;
    memset(&agg_expr[a], 0, sizeof(agg_expr[a]));
    if (kind != AIGEN_REL_AGG_COUNT &&
        !lane_host_gexpr_compile(plan, input_types, AIGEN_REL_MAX_COLUMNS,
                                 node->u.group.aggregate[a].expr,
                                 &agg_expr[a]))
      return 0;
  }
  uint64_t groups = *groups_io;
  uint64_t hash_mask = hash_capacity ? hash_capacity - 1u : 0;
  for (uint64_t row = 0; row < rows; ++row) {
    uint64_t physical = selection ? selection[row] : row;
    aigen_raw_slice slices[AIGEN_REL_MAX_GROUP_KEYS];
    const char *slice_data[AIGEN_REL_MAX_GROUP_KEYS];
    int64_t numerics[AIGEN_REL_MAX_GROUP_KEYS];
    uint64_t hash = 0xcbf29ce484222325ull;
    for (uint32_t k = 0; k < key_count; ++k) {
      uint64_t part;
      if (key_is_const[k]) {
        numerics[k] = key_const[k];
        part = (uint64_t)key_const[k];
      } else if (key_is_str[k]) {
        aigen_raw_slice slice =
            ((const aigen_raw_slice *)key_data[k])[physical];
        slices[k] = slice;
        slice_data[k] = key_base[k] + slice.offset;
        part = lane_hash_bytes_inline(slice_data[k], slice.length);
      } else {
        int64_t value;
        if (key_types[k] == AIGEN_REL_TYPE_I32 ||
            key_types[k] == AIGEN_REL_TYPE_DATE)
          value = ((const int32_t *)key_data[k])[physical];
        else
          value = ((const int64_t *)key_data[k])[physical];
        numerics[k] = value;
        part = (uint64_t)value;
      }
      hash ^= part;
      hash *= 0x100000001b3ull;
      hash ^= hash >> 29;
    }
    uint64_t group_id = 0;
    uint64_t insert_slot = 0;
    int create = 0;
    if (sorted) {
      if (groups == 0) {
        create = 1;
      } else {
        int64_t previous =
            out_key_i32[0]
                ? (int64_t)((const int32_t *)out_key_data[0])[groups - 1u]
                : ((const int64_t *)out_key_data[0])[groups - 1u];
        if (numerics[0] == previous) {
          group_id = groups - 1u;
        } else {
          create = 1;
        }
      }
    } else {
      uint64_t slot = hash & hash_mask;
      for (;;) {
        uint32_t entry = slots[slot];
        if (entry == 0) {
          create = 1;
          insert_slot = slot;
          break;
        }
        uint64_t candidate = (uint64_t)(entry - 1u);
        int equal = 1;
        for (uint32_t k = 0; k < key_count; ++k) {
          if (key_is_const[k]) {
            continue;
          }
          if (key_is_str[k]) {
            const aigen_raw_slice *stored =
                (const aigen_raw_slice *)out_key_data[k] + candidate;
            if (stored->length != slices[k].length ||
                !lane_key_equal_inline(slice_data[k], slices[k].length,
                                       out_key_base[k] + stored->offset,
                                       stored->length)) {
              equal = 0;
              break;
            }
          } else if (out_key_i32[k]) {
            if (numerics[k] !=
                (int64_t)((const int32_t *)out_key_data[k])[candidate]) {
              equal = 0;
              break;
            }
          } else if (numerics[k] !=
                     ((const int64_t *)out_key_data[k])[candidate]) {
            equal = 0;
            break;
          }
        }
        if (equal) {
          group_id = candidate;
          break;
        }
        slot = (slot + 1u) & hash_mask;
      }
    }
    if (create) {
      if (groups >= output->capacity)
        return -1;
      group_id = groups++;
      if (!sorted)
        slots[insert_slot] = (uint32_t)(group_id + 1u);
      for (uint32_t k = 0; k < key_count; ++k) {
        if (key_is_str[k])
          ((aigen_raw_slice *)out_key_data[k])[group_id] = slices[k];
        else if (out_key_i32[k])
          ((int32_t *)out_key_data[k])[group_id] = (int32_t)numerics[k];
        else
          ((int64_t *)out_key_data[k])[group_id] = numerics[k];
      }
      for (uint32_t a = 0; a < agg_count; ++a) {
        int64_t neutral = 0;
        if (agg_kinds[a] == AIGEN_REL_AGG_MIN)
          neutral = agg_output_i32[a] ? INT32_MAX : INT64_MAX;
        else if (agg_kinds[a] == AIGEN_REL_AGG_MAX)
          neutral = agg_output_i32[a] ? INT32_MIN : INT64_MIN;
        if (agg_output_i32[a])
          ((int32_t *)agg_output[a])[group_id] = (int32_t)neutral;
        else
          ((int64_t *)agg_output[a])[group_id] = neutral;
      }
    }
    for (uint32_t a = 0; a < agg_count; ++a) {
      int64_t current =
          agg_output_i32[a]
              ? (int64_t)((const int32_t *)agg_output[a])[group_id]
              : ((const int64_t *)agg_output[a])[group_id];
      int64_t updated;
      if (agg_kinds[a] == AIGEN_REL_AGG_COUNT) {
        updated = (int64_t)((uint64_t)current + 1u);
      } else {
        int64_t argument;
        if (agg_expr[a].kind == LANE_HOST_GEXPR_STR_OR_EQ) {
          argument = lane_host_gexpr_eval_str(&agg_expr[a], in_data, in_base,
                                              physical);
        } else if (agg_expr[a].kind == LANE_HOST_GEXPR_LIKE_MUL) {
          aigen_raw_slice slice =
              ((const aigen_raw_slice *)in_data[agg_expr[a].like_column])
                  [physical];
          const char *text =
              in_base[agg_expr[a].like_column] + slice.offset;
          if (!aigen_rel_like_program_bytes(
                  text, slice.length, agg_expr[a].like_pattern,
                  agg_expr[a].like_pattern_length, &agg_expr[a].like_program))
            argument = 0;
          else {
            lane_host_gexpr inner = agg_expr[a];
            inner.kind = agg_expr[a].like_inner_kind;
            argument = lane_host_gexpr_eval(&inner, in_data, physical);
          }
        } else {
          argument = lane_host_gexpr_eval(&agg_expr[a], in_data, physical);
        }
        if (agg_kinds[a] == AIGEN_REL_AGG_SUM)
          updated = (int64_t)((uint64_t)current + (uint64_t)argument);
        else if (agg_kinds[a] == AIGEN_REL_AGG_MIN)
          updated = argument < current ? argument : current;
        else
          updated = argument > current ? argument : current;
      }
      if (agg_output_i32[a])
        ((int32_t *)agg_output[a])[group_id] = (int32_t)updated;
      else
        ((int64_t *)agg_output[a])[group_id] = updated;
    }
  }
  *groups_io = groups;
  output->rows = groups;
  return 1;
}

static int lane_group_single_numeric(const aigen_rel_plan *plan,
                                     const aigen_rel_node *node) {
  if (!plan || !node || node->kind != AIGEN_REL_NODE_GROUP ||
      node->u.group.group_count != 1 ||
      node->u.group.input >= plan->node_count)
    return 0;
  uint32_t key_expr = node->u.group.group_key[0];
  if (key_expr >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[key_expr];
  const aigen_rel_node *input = &plan->node[node->u.group.input];
  if (expr->kind != AIGEN_REL_EXPR_COLUMN || expr->column >= input->out_count)
    return 0;
  if (input->out_types[expr->column] == AIGEN_REL_TYPE_STR)
    return 0;
  for (uint32_t a = 0; a < node->u.group.aggregate_count; ++a) {
    if (node->u.group.aggregate[a].kind == AIGEN_REL_AGG_COUNT)
      continue;
    uint32_t arg = node->u.group.aggregate[a].expr;
    lane_host_gexpr compiled;
    if (!lane_host_gexpr_compile(plan, input->out_types, input->out_count,
                                 arg, &compiled) ||
        compiled.kind == LANE_HOST_GEXPR_STR_OR_EQ ||
        compiled.kind == LANE_HOST_GEXPR_LIKE_MUL)
      return 0;
  }
  return 1;
}

static int lane_host_group_single_rows(const aigen_rel_plan *plan,
                                       const aigen_rel_node *node,
                                       const aigen_rel_type *input_types,
                                       const void *const *in_data,
                                       const uint64_t *selection, uint64_t rows,
                                       aigen_rel_table *output, uint32_t *slots,
                                       uint64_t hash_capacity, int sorted,
                                       int direct, int64_t domain_min,
                                       uint64_t *groups_io) {
  uint32_t key_expr = node->u.group.group_key[0];
  uint32_t key_column = plan->expr[key_expr].column;
  aigen_rel_type key_type = input_types[key_column];
  int key_i32 = key_type == AIGEN_REL_TYPE_I32 ||
                key_type == AIGEN_REL_TYPE_DATE;
  int out_key_i32 = output->types[0] == AIGEN_REL_TYPE_I32 ||
                    output->types[0] == AIGEN_REL_TYPE_DATE;
  const void *key_data = in_data[key_column];
  void *out_key = output->data[0];
  uint32_t agg_count = node->u.group.aggregate_count;
  const void *agg_input[AIGEN_REL_MAX_AGGS];
  void *agg_output[AIGEN_REL_MAX_AGGS];
  aigen_rel_agg_kind agg_kinds[AIGEN_REL_MAX_AGGS];
  lane_host_gexpr agg_expr[AIGEN_REL_MAX_AGGS];
  int agg_is_column[AIGEN_REL_MAX_AGGS];
  int agg_input_i32[AIGEN_REL_MAX_AGGS];
  int agg_output_i32[AIGEN_REL_MAX_AGGS];
  for (uint32_t a = 0; a < agg_count; ++a) {
    aigen_rel_agg_kind kind = node->u.group.aggregate[a].kind;
    uint32_t column = 1u + a;
    agg_kinds[a] = kind;
    agg_output[a] = output->data[column];
    agg_output_i32[a] = output->types[column] == AIGEN_REL_TYPE_I32 ||
                        output->types[column] == AIGEN_REL_TYPE_DATE;
    agg_input[a] = NULL;
    agg_input_i32[a] = 0;
    agg_is_column[a] = 0;
    memset(&agg_expr[a], 0, sizeof(agg_expr[a]));
    if (kind != AIGEN_REL_AGG_COUNT) {
      if (!lane_host_gexpr_compile(plan, input_types, AIGEN_REL_MAX_COLUMNS,
                                   node->u.group.aggregate[a].expr,
                                   &agg_expr[a]))
        return 0;
      agg_is_column[a] = agg_expr[a].kind == LANE_HOST_GEXPR_COLUMN;
      if (agg_is_column[a]) {
        uint32_t input_column = agg_expr[a].col_a;
        aigen_rel_type input_type = input_types[input_column];
        agg_input[a] = in_data[input_column];
        agg_input_i32[a] = input_type == AIGEN_REL_TYPE_I32 ||
                           input_type == AIGEN_REL_TYPE_DATE;
      }
    }
  }
  uint64_t groups = *groups_io;
  uint64_t hash_mask = hash_capacity ? hash_capacity - 1u : 0;
  if (direct && key_i32 && out_key_i32) {
    int32_t *okey = (int32_t *)out_key;
    uint64_t tail = (uint64_t)domain_min;
    if (agg_count == 2 && agg_kinds[0] == AIGEN_REL_AGG_SUM &&
        agg_kinds[1] == AIGEN_REL_AGG_COUNT && agg_is_column[0] &&
        !agg_input_i32[0] && !agg_output_i32[0] && !agg_output_i32[1]) {
      const int32_t *keys = (const int32_t *)key_data;
      const int64_t *sum_in = (const int64_t *)agg_input[0];
      int64_t *sum_out = (int64_t *)agg_output[0];
      int64_t *count_out = (int64_t *)agg_output[1];
      uint64_t g = groups;
      /* Dense reused domains keep one interleaved sum/count cell per key in
       * L2/L3 and compact first-seen order into the output columns. */
      if (groups == 0 && hash_capacity > 0 &&
          rows >= hash_capacity * 4u) {
        typedef struct {
          int64_t sum;
          int64_t count;
        } lane_direct_sum_count;
        lane_direct_sum_count *acc =
            calloc((size_t)hash_capacity, sizeof(*acc));
        if (!acc)
          return -1;
        uint32_t *seen = (uint32_t *)slots;
        uint64_t seen_count = 0;
        for (uint64_t row = 0; row < rows; ++row) {
#if defined(__GNUC__) || defined(__clang__)
          if (row + 16u < rows) {
            uint64_t future = selection ? selection[row + 16u] : row + 16u;
            uint64_t future_index =
                (uint64_t)(int64_t)keys[future] - tail;
            if (future_index < hash_capacity)
              __builtin_prefetch(&acc[future_index], 1, 0);
          }
#endif
          uint64_t physical = selection ? selection[row] : row;
          int32_t key = keys[physical];
          uint64_t index = (uint64_t)(int64_t)key - tail;
          if (index >= hash_capacity) {
            free(acc);
            return -1;
          }
          lane_direct_sum_count *cell = &acc[index];
          if (cell->count == 0)
            seen[seen_count++] = (uint32_t)index;
          cell->sum =
              (int64_t)((uint64_t)cell->sum + (uint64_t)sum_in[physical]);
          cell->count++;
        }
        for (uint64_t index = 0; index < seen_count; ++index) {
          uint32_t domain_index = seen[index];
          okey[index] = (int32_t)((uint64_t)domain_index + tail);
          sum_out[index] = acc[domain_index].sum;
          count_out[index] = acc[domain_index].count;
        }
        free(acc);
        *groups_io = seen_count;
        output->rows = seen_count;
        return 1;
      }
      if (!selection) {
        for (uint64_t row = 0; row < rows; ++row) {
          int32_t key = keys[row];
          uint64_t index = (uint64_t)(int64_t)key - tail;
          uint32_t entry = slots[index];
          uint32_t group_id;
          if (entry == 0) {
            if (g >= output->capacity)
              return -1;
            group_id = (uint32_t)g++;
            slots[index] = group_id + 1u;
            okey[group_id] = key;
            sum_out[group_id] = 0;
            count_out[group_id] = 0;
          } else {
            group_id = entry - 1u;
          }
          sum_out[group_id] =
              (int64_t)((uint64_t)sum_out[group_id] +
                        (uint64_t)sum_in[row]);
          count_out[group_id] =
              (int64_t)((uint64_t)count_out[group_id] + 1u);
        }
      } else {
        for (uint64_t row = 0; row < rows; ++row) {
          uint64_t physical = selection[row];
          int32_t key = keys[physical];
          uint64_t index = (uint64_t)(int64_t)key - tail;
          uint32_t entry = slots[index];
          uint32_t group_id;
          if (entry == 0) {
            if (g >= output->capacity)
              return -1;
            group_id = (uint32_t)g++;
            slots[index] = group_id + 1u;
            okey[group_id] = key;
            sum_out[group_id] = 0;
            count_out[group_id] = 0;
          } else {
            group_id = entry - 1u;
          }
          sum_out[group_id] =
              (int64_t)((uint64_t)sum_out[group_id] +
                        (uint64_t)sum_in[physical]);
          count_out[group_id] =
              (int64_t)((uint64_t)count_out[group_id] + 1u);
        }
      }
      groups = g;
      *groups_io = groups;
      output->rows = groups;
      return 1;
    }
    if (agg_count == 1 && agg_kinds[0] == AIGEN_REL_AGG_SUM &&
        !agg_output_i32[0] && !agg_is_column[0] && groups == 0 &&
        hash_capacity > 0 && rows >= hash_capacity * 4u) {
      const int32_t *keys = (const int32_t *)key_data;
      int64_t *sum_out = (int64_t *)agg_output[0];
      int64_t *acc = calloc((size_t)hash_capacity, sizeof(*acc));
      uint8_t *seen_flag = calloc((size_t)hash_capacity, sizeof(*seen_flag));
      if (!acc || !seen_flag) {
        free(acc);
        free(seen_flag);
        return -1;
      }
      uint32_t *seen = slots;
      uint64_t seen_count = 0;
      for (uint64_t row = 0; row < rows; ++row) {
#if defined(__GNUC__) || defined(__clang__)
        if (row + 16u < rows) {
          uint64_t future = selection ? selection[row + 16u] : row + 16u;
          uint64_t future_index = (uint64_t)(int64_t)keys[future] - tail;
          if (future_index < hash_capacity)
            __builtin_prefetch(&acc[future_index], 1, 0);
        }
#endif
        uint64_t physical = selection ? selection[row] : row;
        int32_t key = keys[physical];
        uint64_t index = (uint64_t)(int64_t)key - tail;
        if (index >= hash_capacity) {
          free(acc);
          free(seen_flag);
          return -1;
        }
        if (!seen_flag[index]) {
          seen_flag[index] = 1;
          seen[seen_count++] = (uint32_t)index;
        }
        int64_t argument =
            lane_host_gexpr_eval(&agg_expr[0], in_data, physical);
        acc[index] = (int64_t)((uint64_t)acc[index] + (uint64_t)argument);
      }
      for (uint64_t index = 0; index < seen_count; ++index) {
        uint32_t domain_index = seen[index];
        okey[index] = (int32_t)((uint64_t)domain_index + tail);
        sum_out[index] = acc[domain_index];
      }
      free(acc);
      free(seen_flag);
      *groups_io = seen_count;
      output->rows = seen_count;
      return 1;
    }
    if (agg_count == 1 && agg_kinds[0] == AIGEN_REL_AGG_COUNT &&
        !agg_output_i32[0]) {
      const int32_t *keys = (const int32_t *)key_data;
      int64_t *count_out = (int64_t *)agg_output[0];
      uint64_t g = groups;
      /* Dense reused count-only domains accumulate one uint32 cell per key
       * and compact first-seen order, halving random cache-line traffic. */
      if (groups == 0 && hash_capacity > 0 &&
          rows >= hash_capacity * 4u) {
        uint32_t *acc = calloc((size_t)hash_capacity, sizeof(*acc));
        if (!acc)
          return -1;
        uint32_t *seen = (uint32_t *)slots;
        uint64_t seen_count = 0;
        for (uint64_t row = 0; row < rows; ++row) {
#if defined(__GNUC__) || defined(__clang__)
          if (row + 16u < rows) {
            uint64_t future = selection ? selection[row + 16u] : row + 16u;
            uint64_t future_index =
                (uint64_t)(int64_t)keys[future] - tail;
            if (future_index < hash_capacity)
              __builtin_prefetch(&acc[future_index], 1, 0);
          }
#endif
          uint64_t physical = selection ? selection[row] : row;
          int32_t key = keys[physical];
          uint64_t index = (uint64_t)(int64_t)key - tail;
          if (index >= hash_capacity) {
            free(acc);
            return -1;
          }
          if (acc[index] == 0)
            seen[seen_count++] = (uint32_t)index;
          acc[index]++;
        }
        for (uint64_t index = 0; index < seen_count; ++index) {
          uint32_t domain_index = seen[index];
          okey[index] = (int32_t)((uint64_t)domain_index + tail);
          count_out[index] = (int64_t)acc[domain_index];
        }
        free(acc);
        *groups_io = seen_count;
        output->rows = seen_count;
        return 1;
      }
      for (uint64_t row = 0; row < rows; ++row) {
        uint64_t physical = selection ? selection[row] : row;
        int32_t key = keys[physical];
        uint64_t index = (uint64_t)(int64_t)key - tail;
        uint32_t entry = slots[index];
        uint32_t group_id;
        if (entry == 0) {
          if (g >= output->capacity)
            return -1;
          group_id = (uint32_t)g++;
          slots[index] = group_id + 1u;
          okey[group_id] = key;
          count_out[group_id] = 0;
        } else {
          group_id = entry - 1u;
        }
        count_out[group_id] = (int64_t)((uint64_t)count_out[group_id] + 1u);
      }
      groups = g;
      *groups_io = groups;
      output->rows = groups;
      return 1;
    }
  }
  if (sorted && key_i32 && out_key_i32) {
    const int32_t *keys = (const int32_t *)key_data;
    int32_t *okey = (int32_t *)out_key;
    uint64_t g = groups;
    /* Sorted runs keep the active group's aggregates in registers and flush
     * once per key change, avoiding a dependent load/store to the output row
     * for every input row. */
    if (agg_count == 1 && agg_kinds[0] == AIGEN_REL_AGG_SUM &&
        agg_is_column[0] && !agg_input_i32[0] && !agg_output_i32[0]) {
      const int64_t *sum_in = (const int64_t *)agg_input[0];
      int64_t *sum_out = (int64_t *)agg_output[0];
      int have_last = g > 0;
      int32_t last_key = have_last ? okey[g - 1u] : 0;
      uint64_t current_sum =
          have_last ? (uint64_t)sum_out[g - 1u] : 0;
      for (uint64_t row = 0; row < rows; ++row) {
        uint64_t physical = selection ? selection[row] : row;
        int32_t key = keys[physical];
        if (!have_last || key != last_key) {
          if (have_last)
            sum_out[g - 1u] = (int64_t)current_sum;
          if (g >= output->capacity)
            return -1;
          uint64_t group_id = g++;
          okey[group_id] = key;
          current_sum = 0;
          last_key = key;
          have_last = 1;
        }
        current_sum += (uint64_t)sum_in[physical];
      }
      if (have_last)
        sum_out[g - 1u] = (int64_t)current_sum;
      groups = g;
      *groups_io = groups;
      output->rows = groups;
      return 1;
    }
    if (agg_count == 2 && agg_kinds[0] == AIGEN_REL_AGG_MIN &&
        agg_kinds[1] == AIGEN_REL_AGG_MAX && agg_is_column[0] &&
        agg_is_column[1] && agg_input_i32[0] &&
        agg_input_i32[1] && agg_output_i32[0] && agg_output_i32[1] &&
        agg_input[0] == agg_input[1]) {
      const int32_t *arg = (const int32_t *)agg_input[0];
      int32_t *out_min = (int32_t *)agg_output[0];
      int32_t *out_max = (int32_t *)agg_output[1];
      int have_last = g > 0;
      int32_t last_key = have_last ? okey[g - 1u] : 0;
      int32_t current_min = have_last ? out_min[g - 1u] : INT32_MAX;
      int32_t current_max = have_last ? out_max[g - 1u] : INT32_MIN;
      for (uint64_t row = 0; row < rows; ++row) {
        uint64_t physical = selection ? selection[row] : row;
        int32_t key = keys[physical];
        if (!have_last || key != last_key) {
          if (have_last) {
            out_min[g - 1u] = current_min;
            out_max[g - 1u] = current_max;
          }
          if (g >= output->capacity)
            return -1;
          uint64_t group_id = g++;
          okey[group_id] = key;
          current_min = INT32_MAX;
          current_max = INT32_MIN;
          last_key = key;
          have_last = 1;
        }
        int32_t value = arg[physical];
        current_min = value < current_min ? value : current_min;
        current_max = value > current_max ? value : current_max;
      }
      if (have_last) {
        out_min[g - 1u] = current_min;
        out_max[g - 1u] = current_max;
      }
      groups = g;
      *groups_io = groups;
      output->rows = groups;
      return 1;
    }
    if (agg_count == 3 && agg_kinds[0] == AIGEN_REL_AGG_COUNT &&
        agg_kinds[1] == AIGEN_REL_AGG_MIN &&
        agg_kinds[2] == AIGEN_REL_AGG_MAX && agg_is_column[1] &&
        agg_is_column[2] && agg_input_i32[1] &&
        agg_input_i32[2] && agg_output_i32[1] && agg_output_i32[2] &&
        !agg_output_i32[0] && agg_input[1] == agg_input[2]) {
      const int32_t *arg = (const int32_t *)agg_input[1];
      int32_t *out_min = (int32_t *)agg_output[1];
      int32_t *out_max = (int32_t *)agg_output[2];
      int64_t *out_count = (int64_t *)agg_output[0];
      int have_last = g > 0;
      int32_t last_key = have_last ? okey[g - 1u] : 0;
      uint64_t current_count =
          have_last ? (uint64_t)out_count[g - 1u] : 0;
      int32_t current_min = have_last ? out_min[g - 1u] : INT32_MAX;
      int32_t current_max = have_last ? out_max[g - 1u] : INT32_MIN;
      for (uint64_t row = 0; row < rows; ++row) {
        uint64_t physical = selection ? selection[row] : row;
        int32_t key = keys[physical];
        if (!have_last || key != last_key) {
          if (have_last) {
            out_count[g - 1u] = (int64_t)current_count;
            out_min[g - 1u] = current_min;
            out_max[g - 1u] = current_max;
          }
          if (g >= output->capacity)
            return -1;
          uint64_t group_id = g++;
          okey[group_id] = key;
          current_count = 0;
          current_min = INT32_MAX;
          current_max = INT32_MIN;
          last_key = key;
          have_last = 1;
        }
        current_count++;
        int32_t value = arg[physical];
        current_min = value < current_min ? value : current_min;
        current_max = value > current_max ? value : current_max;
      }
      if (have_last) {
        out_count[g - 1u] = (int64_t)current_count;
        out_min[g - 1u] = current_min;
        out_max[g - 1u] = current_max;
      }
      groups = g;
      *groups_io = groups;
      output->rows = groups;
      return 1;
    }
  }
  for (uint64_t row = 0; row < rows; ++row) {
    uint64_t physical = selection ? selection[row] : row;
    int64_t key = key_i32
                      ? (int64_t)((const int32_t *)key_data)[physical]
                      : ((const int64_t *)key_data)[physical];
    uint64_t group_id = 0;
    uint64_t slot = 0;
    int create = 0;
    if (direct) {
      uint64_t index = (uint64_t)key - (uint64_t)domain_min;
      if (index >= hash_capacity)
        return -1;
      uint32_t entry = slots[index];
      if (entry == 0) {
        create = 1;
        slot = index;
      } else {
        group_id = (uint64_t)(entry - 1u);
      }
    } else if (sorted) {
      if (groups == 0) {
        create = 1;
      } else {
        int64_t previous =
            out_key_i32
                ? (int64_t)((const int32_t *)out_key)[groups - 1u]
                : ((const int64_t *)out_key)[groups - 1u];
        if (key == previous)
          group_id = groups - 1u;
        else
          create = 1;
      }
    } else {
      uint64_t hashed = 0xcbf29ce484222325ull ^ (uint64_t)key;
      hashed *= 0x100000001b3ull;
      hashed ^= hashed >> 29;
      slot = hashed & hash_mask;
      for (;;) {
        uint32_t entry = slots[slot];
        if (entry == 0) {
          create = 1;
          break;
        }
        uint64_t candidate = (uint64_t)(entry - 1u);
        int64_t stored = out_key_i32
                             ? (int64_t)((const int32_t *)out_key)[candidate]
                             : ((const int64_t *)out_key)[candidate];
        if (stored == key) {
          group_id = candidate;
          break;
        }
        slot = (slot + 1u) & hash_mask;
      }
    }
    if (create) {
      if (groups >= output->capacity)
        return -1;
      group_id = groups++;
      if (!sorted)
        slots[slot] = (uint32_t)(group_id + 1u);
      if (out_key_i32)
        ((int32_t *)out_key)[group_id] = (int32_t)key;
      else
        ((int64_t *)out_key)[group_id] = key;
      for (uint32_t a = 0; a < agg_count; ++a) {
        int64_t neutral = 0;
        if (agg_kinds[a] == AIGEN_REL_AGG_MIN)
          neutral = agg_output_i32[a] ? INT32_MAX : INT64_MAX;
        else if (agg_kinds[a] == AIGEN_REL_AGG_MAX)
          neutral = agg_output_i32[a] ? INT32_MIN : INT64_MIN;
        if (agg_output_i32[a])
          ((int32_t *)agg_output[a])[group_id] = (int32_t)neutral;
        else
          ((int64_t *)agg_output[a])[group_id] = neutral;
      }
    }
    for (uint32_t a = 0; a < agg_count; ++a) {
      int64_t current =
          agg_output_i32[a]
              ? (int64_t)((const int32_t *)agg_output[a])[group_id]
              : ((const int64_t *)agg_output[a])[group_id];
      int64_t updated;
      if (agg_kinds[a] == AIGEN_REL_AGG_COUNT) {
        updated = (int64_t)((uint64_t)current + 1u);
      } else {
        int64_t argument =
            agg_is_column[a]
                ? (agg_input_i32[a]
                       ? (int64_t)((const int32_t *)agg_input[a])[physical]
                       : ((const int64_t *)agg_input[a])[physical])
                : lane_host_gexpr_eval(&agg_expr[a], in_data, physical);
        if (agg_kinds[a] == AIGEN_REL_AGG_SUM)
          updated = (int64_t)((uint64_t)current + (uint64_t)argument);
        else if (agg_kinds[a] == AIGEN_REL_AGG_MIN)
          updated = argument < current ? argument : current;
        else
          updated = argument > current ? argument : current;
      }
      if (agg_output_i32[a])
        ((int32_t *)agg_output[a])[group_id] = (int32_t)updated;
      else
        ((int64_t *)agg_output[a])[group_id] = updated;
    }
  }
  *groups_io = groups;
  output->rows = groups;
  return 1;
}

static int lane_group_key_domain(const aigen_rel_plan *plan,
                                 const aigen_rel_node *node,
                                 const aigen_rel_table *input,
                                 int64_t *min_out, uint64_t *domain_out) {
  if (node->u.group.group_count != 1 || input->rows == 0)
    return 0;
  uint32_t key_expr = node->u.group.group_key[0];
  if (key_expr >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[key_expr];
  if (expr->kind != AIGEN_REL_EXPR_COLUMN ||
      expr->column >= input->column_count ||
      input->data[expr->column] == NULL)
    return 0;
  uint32_t column = expr->column;
  const uint64_t *selection = input->selection;
  aigen_rel_type type = input->types[column];
  int64_t min_value = 0;
  int64_t max_value = 0;
  if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE) {
    const int32_t *values = input->data[column];
    min_value = max_value = values[selection ? selection[0] : 0];
    for (uint64_t row = 1; row < input->rows; ++row) {
      int32_t value = values[selection ? selection[row] : row];
      if (value < min_value)
        min_value = value;
      if (value > max_value)
        max_value = value;
    }
  } else if (type == AIGEN_REL_TYPE_I64) {
    const int64_t *values = input->data[column];
    min_value = max_value = values[selection ? selection[0] : 0];
    for (uint64_t row = 1; row < input->rows; ++row) {
      int64_t value = values[selection ? selection[row] : row];
      if (value < min_value)
        min_value = value;
      if (value > max_value)
        max_value = value;
    }
  } else {
    return 0;
  }
  uint64_t span =
      (uint64_t)max_value - (uint64_t)min_value + 1u;
  if (span == 0)
    return 0;
  *min_out = min_value;
  *domain_out = span;
  return 1;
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
  if (lane->flow_group) {
    int used = aigen_rel_flow_group_run(
        lane->flow_group, plan, node_index, input, &state->table[node_index],
        error, capacity);
    if (used > 0) {
      state->table_owned[node_index] = 1;
      if (profile)
        profile->group_flow_bridge = 1;
      return 1;
    }
  }
  uint64_t hash_capacity = 1;
  size_t slots_bytes = 0;
  int slots_mapped = 0;
  uint32_t *slots = NULL;
  int group_domain_mode = 0;
  int64_t group_domain_min = 0;
  int single_numeric = lane_group_single_numeric(plan, node);
  if (!sorted) {
    uint64_t domain = 0;
    int64_t domain_min = 0;
    if (single_numeric &&
        lane_group_key_domain(plan, node, input, &domain_min, &domain)) {
      group_domain_mode =
          aigen_rel_policy_group_domain_admit(input->rows, domain);
      group_domain_min = domain_min;
      hash_capacity =
          group_domain_mode
              ? domain
              : aigen_rel_policy_group_domain_buckets(input->rows, domain);
    } else {
      hash_capacity = aigen_rel_policy_group_buckets(input->rows);
    }
    if (profile) {
      profile->buckets = hash_capacity;
      profile->group_domain = group_domain_mode ? 1u : 0u;
    }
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
  if (aigen_rel_group_host_only(plan, node_index)) {
    if (profile)
      profile->group_host = 1;
    uint64_t groups = 0;
    int ok;
    if (single_numeric) {
      ok = lane_host_group_single_rows(
          plan, node, input->types, (const void *const *)input->data,
          input->selection, input->rows, output, slots, hash_capacity, sorted,
          group_domain_mode != 0, group_domain_min, &groups);
    } else {
      ok = lane_host_group_rows(
          plan, node, input->types, (const void *const *)input->data,
          input->base, input->selection, input->rows, output, slots,
          hash_capacity, sorted, &groups);
    }
    if (!ok) {
      aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
      lane_error(error, capacity, "rel lane: host group output overflow");
      return 0;
    }
    aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
    return 1;
  }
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
  io.group_last = UINT64_MAX;
  io.group_domain = (uint64_t)group_domain_mode;
  io.group_domain_min = group_domain_min;
  io.out_rows = 0;
  lane->group[node_index](&io);
  output->rows = io.out_rows;
  aigen_rel_buffer_free(slots, slots_bytes, slots_mapped);
  return 1;
}

static void lane_filter_run(aigen_rel_lane *lane, uint32_t node_index,
                            aigen_rel_io *io) {
  if (lane->host_filter[node_index]) {
    uint64_t out_rows = 0;
    aigen_rel_host_filter_apply(
        (const aigen_rel_host_filter *)lane->host_filter[node_index],
        io->in_rows, (const void *const *)io->in_col,
        (const char *const *)io->in_base, io->in_sel, io->out_sel, &out_rows);
    io->out_rows = out_rows;
    return;
  }
  lane->filter[node_index](io);
}

static int lane_filter_string_like(const aigen_rel_plan *plan,
                                   const aigen_rel_node *node,
                                   const aigen_rel_table *input,
                                   aigen_rel_table *output,
                                   aigen_rel_node_profile *profile) {
  const aigen_rel_expr *expr = &plan->expr[node->u.filter.predicate];
  int negate = 0;
  while (expr->kind == AIGEN_REL_EXPR_NOT) {
    negate = !negate;
    if (expr->left >= plan->expr_count)
      return 0;
    expr = &plan->expr[expr->left];
  }
  if (expr->kind != AIGEN_REL_EXPR_STR_LIKE ||
      expr->left >= plan->expr_count || expr->right >= plan->expr_count)
    return 0;
  const aigen_rel_expr *left = &plan->expr[expr->left];
  const aigen_rel_expr *literal = &plan->expr[expr->right];
  if (left->kind != AIGEN_REL_EXPR_COLUMN ||
      literal->kind != AIGEN_REL_EXPR_CONST_STR)
    return 0;
  uint32_t column = left->column;
  if (column >= input->column_count ||
      input->types[column] != AIGEN_REL_TYPE_STR ||
      !input->base[column] || !input->data[column])
    return 0;
  if (input->rows == 0) {
    output->rows = 0;
    if (profile) {
      profile->mode = 4;
      profile->selected_output = 1;
    }
    return 1;
  }
  const char *pattern = literal->text ? literal->text : "";
  aigen_rel_like_program program;
  aigen_rel_like_compile_pattern(pattern, literal->text_length, &program);
  uint64_t selected = aigen_rel_filter_like_rows(
      (const char *)input->base[column],
      (const aigen_raw_slice *)input->data[column], input->rows,
      input->selection, pattern, literal->text_length, &program, negate,
      output->selection);
  output->rows = selected;
  if (profile) {
    profile->mode = 4;
    profile->selected_output = 1;
  }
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
  if (lane->host_filter[node_index]) {
    uint64_t selected = 0;
    aigen_rel_host_filter_apply(
        (const aigen_rel_host_filter *)lane->host_filter[node_index],
        input->rows, (const void *const *)input->data,
        (const char *const *)input->base, input->selection, output->selection,
        &selected);
    output->rows = selected;
    if (profile) {
      const aigen_rel_host_filter *host_filter =
          (const aigen_rel_host_filter *)lane->host_filter[node_index];
      profile->selected_output = 1;
      profile->filter_host_range =
          host_filter->kind == AIGEN_REL_HOST_FILTER_RANGE ? 1u : 0u;
      profile->filter_host_compare_simd =
          aigen_rel_host_filter_vector_compare(host_filter) ? 1u : 0u;
    }
    return 1;
  }
  if (lane_filter_string_like(plan, node, input, output, profile))
    return 1;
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
  lane_filter_run(lane, node_index, &io);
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

static void lane_expr_column_mask(const aigen_rel_plan *plan,
                                  uint32_t expr_index, uint64_t *mask) {
  if (expr_index == AIGEN_REL_INVALID || expr_index >= plan->expr_count)
    return;
  const aigen_rel_expr *expr = &plan->expr[expr_index];
  if (expr->kind == AIGEN_REL_EXPR_COLUMN) {
    if (expr->column < 64u)
      *mask |= 1ull << expr->column;
    return;
  }
  if (expr->kind == AIGEN_REL_EXPR_CONST_I64 ||
      expr->kind == AIGEN_REL_EXPR_CONST_STR)
    return;
  lane_expr_column_mask(plan, expr->left, mask);
  lane_expr_column_mask(plan, expr->right, mask);
}

static uint64_t lane_row_mask(uint32_t column_count) {
  if (column_count >= 64u)
    return ~0ull;
  return column_count == 0 ? 0ull : ((1ull << column_count) - 1u);
}

static void lane_compute_live_masks(const aigen_rel_plan *plan,
                                    uint64_t live[AIGEN_REL_MAX_NODES]) {
  memset(live, 0, sizeof(uint64_t) * AIGEN_REL_MAX_NODES);
  if (plan->root >= plan->node_count)
    return;
  live[plan->root] = lane_row_mask(plan->node[plan->root].out_count);
  for (uint32_t cursor = plan->node_count; cursor > 0; --cursor) {
    uint32_t node_index = cursor - 1u;
    const aigen_rel_node *node = &plan->node[node_index];
    uint64_t mask = live[node_index];
    switch (node->kind) {
    case AIGEN_REL_NODE_SCAN:
      break;
    case AIGEN_REL_NODE_FILTER: {
      uint64_t input_mask = mask;
      lane_expr_column_mask(plan, node->u.filter.predicate, &input_mask);
      live[node->u.filter.input] |= input_mask;
      break;
    }
    case AIGEN_REL_NODE_PROJECT: {
      uint64_t input_mask = 0;
      for (uint32_t c = 0; c < node->u.project.count; ++c)
        lane_expr_column_mask(plan, node->u.project.expr[c], &input_mask);
      live[node->u.project.input] |= input_mask;
      break;
    }
    case AIGEN_REL_NODE_JOIN: {
      uint64_t left_mask = 0;
      uint64_t right_mask = 0;
      for (uint32_t k = 0; k < node->u.join.key_count; ++k) {
        lane_expr_column_mask(plan, node->u.join.left_key[k], &left_mask);
        lane_expr_column_mask(plan, node->u.join.right_key[k], &right_mask);
      }
      if (node->u.join.kind == AIGEN_REL_JOIN_SEMI ||
          node->u.join.kind == AIGEN_REL_JOIN_ANTI) {
        left_mask |= lane_row_mask(plan->node[node->u.join.left].out_count);
      } else {
        for (uint32_t c = 0; c < node->out_count; ++c) {
          uint32_t source = node->u.join.out_column[c];
          if (source >= 64u)
            continue;
          if (node->u.join.out_side[c] == 0)
            left_mask |= 1ull << source;
          else
            right_mask |= 1ull << source;
        }
      }
      live[node->u.join.left] |= left_mask;
      live[node->u.join.right] |= right_mask;
      break;
    }
    case AIGEN_REL_NODE_GROUP: {
      uint64_t input_mask = 0;
      for (uint32_t k = 0; k < node->u.group.group_count; ++k)
        lane_expr_column_mask(plan, node->u.group.group_key[k], &input_mask);
      for (uint32_t a = 0; a < node->u.group.aggregate_count; ++a)
        lane_expr_column_mask(plan, node->u.group.aggregate[a].expr,
                              &input_mask);
      live[node->u.group.input] |= input_mask;
      break;
    }
    case AIGEN_REL_NODE_TOPN: {
      uint32_t input = node->u.topn.input;
      live[input] |= lane_row_mask(plan->node[input].out_count);
      break;
    }
    }
  }
}

static uint64_t lane_filter_lazy_mask(const aigen_rel_plan *plan,
                                      uint32_t scan_node,
                                      const uint32_t *filter_nodes,
                                      uint32_t filter_count) {
  const aigen_rel_node *scan_spec = &plan->node[scan_node];
  uint64_t eager = 0;
  for (uint32_t index = 0; index < filter_count; ++index) {
    uint32_t filter_node = filter_nodes[index];
    if (filter_node >= plan->node_count)
      continue;
    lane_expr_column_mask(plan, plan->node[filter_node].u.filter.predicate,
                          &eager);
  }
  uint64_t lazy = 0;
  for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
    if ((eager & (1ull << column)) != 0)
      continue;
    aigen_rel_type type = scan_spec->out_types[column];
    if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_I64 ||
        type == AIGEN_REL_TYPE_F64 || type == AIGEN_REL_TYPE_DATE ||
        type == AIGEN_REL_TYPE_DEC2)
      lazy |= 1ull << column;
  }
  return lazy;
}

static uint32_t lane_mask_count(uint64_t mask) {
  uint32_t count = 0;
  while (mask) {
    mask &= mask - 1u;
    count++;
  }
  return count;
}

static void lane_lazy_buffer_map(uint64_t lazy_mask,
                                 unsigned char *storage, size_t stride,
                                 void **buffers) {
  uint32_t slot = 0;
  for (uint32_t column = 0; column < AIGEN_REL_MAX_COLUMNS; ++column) {
    buffers[column] = NULL;
    if ((lazy_mask & (1ull << column)) != 0) {
      buffers[column] = storage + (size_t)slot * stride;
      slot++;
    }
  }
}

static int lane_lazy_decode_sparse(const aigen_raw_tile *tile,
                                   const aigen_raw_column *columns,
                                   uint64_t lazy_mask, const uint64_t *selected,
                                   uint64_t count, void **buffers, char *error,
                                   size_t capacity) {
  if (count == 0 || lazy_mask == 0)
    return 1;
  aigen_raw_decode_target targets[AIGEN_REL_MAX_COLUMNS];
  uint32_t target_count = 0;
  for (uint32_t column = 0; column < AIGEN_REL_MAX_COLUMNS; ++column) {
    if ((lazy_mask & (1ull << column)) == 0 || !buffers[column])
      continue;
    targets[target_count].column = column;
    targets[target_count].type = columns[column].type;
    targets[target_count].target = buffers[column];
    target_count++;
  }
  if (target_count == 0)
    return 1;
  return aigen_raw_tile_decode_selected_multi(
      tile, selected, count, targets, target_count, 1, error, capacity);
}

static void lane_compact_tile(aigen_rel_table *output,
                              const aigen_raw_tile *tile,
                              const uint64_t *selected, uint64_t count,
                              uint64_t target_offset, uint64_t lazy_mask) {
  if (count == 0)
    return;
  for (uint32_t column = 0; column < output->column_count; ++column) {
    if ((lazy_mask & (1ull << column)) != 0)
      continue;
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
    uint32_t scan_node, uint32_t filter_node, const uint32_t *filter_nodes,
    uint32_t filter_count, uint64_t scan_live_mask,
    uint64_t output_live_mask, aigen_rel_node_profile *scan_profile,
    aigen_rel_node_profile *filter_profile, char *error, size_t capacity) {
  const aigen_rel_node *scan_spec = &plan->node[scan_node];
  const aigen_rel_node *filter_spec = &plan->node[filter_node];
  aigen_raw_column columns[AIGEN_REL_MAX_COLUMNS];
  if (!aigen_rel_build_raw_columns(scan_spec, columns)) {
    lane_error(error, capacity, "rel lane: invalid scan node");
    return -1;
  }
  uint64_t dead_scan_mask =
      lane_row_mask(scan_spec->out_count) & ~scan_live_mask;
  uint64_t dead_output_mask =
      lane_row_mask(filter_spec->out_count) & ~output_live_mask;
  /* Only the fused first filter consumes eager columns; later chain filters
   * run after selected-row lazy decode in lane_chain_fallback. */
  uint64_t lazy_mask =
      lane_filter_lazy_mask(plan, scan_node, &filter_node, 1) &
      ~dead_scan_mask;
  uint32_t lazy_columns = lane_mask_count(lazy_mask);
  aigen_raw_tile_reader *reader = NULL;
  if (!aigen_raw_tile_open_provider(
          scan_spec->u.scan.path, columns, scan_spec->u.scan.column_count,
          scan_spec->u.scan.field_count, AIGEN_REL_SCAN_FILTER_TILE_ROWS,
          &lane->scan_pool->provider, &reader, error, capacity))
    return -1;
  if (dead_scan_mask &&
      !aigen_raw_tile_skip_columns(reader, dead_scan_mask, error, capacity)) {
    aigen_raw_tile_close(reader);
    return -1;
  }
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
  lane_filter_run(lane, filter_node, &io);
  uint64_t first_passed = io.out_rows;
  if (!aigen_rel_policy_scan_filter_admit(lazy_columns, scan_spec->out_count,
                                          tile.rows, first_passed)) {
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
  lane_compact_tile(output, &tile, selected, first_passed, 0,
                    dead_output_mask);
  for (uint64_t index = 0; index < first_passed; ++index)
    output->selection[index] = index;
  output->rows = first_passed;
  uint64_t total_rows = tile.rows;
  uint64_t total_passed = first_passed;
  aigen_rel_raw_program raw_program;
  memset(&raw_program, 0, sizeof(raw_program));
  int raw_supported = 0;
  if (filter_count == 1 && filter_node == filter_nodes[0]) {
    raw_supported = aigen_rel_raw_compile(
        plan, scan_spec, filter_spec->u.filter.predicate, &raw_program);
  }
  uint64_t raw_predicate_mask = 0;
  lane_expr_column_mask(plan, filter_spec->u.filter.predicate,
                        &raw_predicate_mask);
  uint32_t raw_predicate_columns = lane_mask_count(raw_predicate_mask);
  int raw_eligible = raw_supported && raw_program.fast_filter_supported;
  int raw_mode = raw_eligible &&
                 aigen_rel_policy_scan_raw_admit(
                     raw_supported, raw_predicate_columns, tile.rows,
                     first_passed);
  int lazy = !raw_mode && aigen_rel_policy_scan_lazy_admit(
                              lazy_columns, scan_spec->out_count, tile.rows,
                              first_passed);
  int compact_lazy =
      lazy && aigen_rel_policy_scan_lazy_compact_admit(
                  lazy_columns, scan_spec->out_count, tile.rows, first_passed);
  if (lazy && !(compact_lazy
                    ? aigen_raw_tile_set_lazy_compact(reader, lazy_mask, error,
                                                       capacity)
                    : aigen_raw_tile_set_lazy(reader, lazy_mask, error,
                                              capacity))) {
    aigen_raw_tile_close(reader);
    return -1;
  }
  uint64_t lazy_rows = 0;
  uint64_t raw_live_mask = lane_row_mask(scan_spec->out_count) &
                           scan_live_mask;
  void *raw_buffers[AIGEN_REL_MAX_COLUMNS] = {0};
  void *raw_arena = NULL;
  uint64_t raw_rows = 0;
  uint64_t raw_candidate_rows = 0;
  uint64_t raw_input_seen = aigen_raw_tile_input_rows(reader);
  if (raw_mode) {
    size_t offsets[AIGEN_REL_MAX_COLUMNS] = {0};
    size_t total = 0;
    for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
      if ((raw_live_mask & (1ull << column)) == 0)
        continue;
      size_t width = aigen_rel_type_width(scan_spec->out_types[column]);
      if (width == 0 ||
          AIGEN_REL_SCAN_FILTER_TILE_ROWS > SIZE_MAX / width) {
        lane_error(error, capacity, "rel lane: raw buffer overflow");
        aigen_raw_tile_close(reader);
        return -1;
      }
      offsets[column] = total;
      total += (size_t)AIGEN_REL_SCAN_FILTER_TILE_ROWS * width;
      total = (total + 7u) & ~(size_t)7u;
    }
    if (total > 0) {
      raw_arena = malloc(total);
      if (!raw_arena) {
        lane_error(error, capacity, "rel lane: raw buffer allocation failed");
        aigen_raw_tile_close(reader);
        return -1;
      }
      for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
        if ((raw_live_mask & (1ull << column)) != 0)
          raw_buffers[column] =
              (unsigned char *)raw_arena + offsets[column];
      }
    }
    if (!aigen_raw_tile_set_filter(reader, &raw_program.fast_filter, error,
                                   capacity)) {
      free(raw_arena);
      aigen_raw_tile_close(reader);
      return -1;
    }
  }
  if (profiling)
    filter_ns += lane_now_ns() - filter_start;
  for (;;) {
    if (profiling)
      parse_start = lane_now_ns();
    got = aigen_raw_tile_next(reader, &tile, error, capacity);
    if (profiling)
      parse_ns += lane_now_ns() - parse_start;
    if (got < 0) {
      free(raw_arena);
      aigen_raw_tile_close(reader);
      return -1;
    }
    if (raw_mode) {
      uint64_t input_now = aigen_raw_tile_input_rows(reader);
      uint64_t input_delta = input_now - raw_input_seen;
      raw_input_seen = input_now;
      total_rows += input_delta;
      raw_rows += input_delta;
    }
    if (got == 0)
      break;
    if (raw_mode) {
      uint64_t raw_started = profiling ? lane_now_ns() : 0;
      uint64_t candidate_count = tile.rows;
      aigen_raw_tile candidate_tile;
      memset(&candidate_tile, 0, sizeof(candidate_tile));
      candidate_tile.rows = candidate_count;
      candidate_tile.base = tile.base;
      candidate_tile.data = (const void *const *)raw_buffers;
      candidate_tile.bytes = tile.bytes;
      for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
        if ((raw_live_mask & (1ull << column)) == 0)
          continue;
        if (!aigen_raw_tile_decode_selected(
                &tile, column, columns[column].type, NULL, candidate_count,
                raw_buffers[column], 0, error, capacity)) {
          free(raw_arena);
          aigen_raw_tile_close(reader);
          return -1;
        }
      }
      if (profiling) {
        parse_ns += lane_now_ns() - raw_started;
        raw_started = lane_now_ns();
      }
      memset(&io, 0, sizeof(io));
      io.in_rows = candidate_count;
      for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
        io.in_col[column] = candidate_tile.data[column];
        io.in_base[column] = tile.base;
      }
      io.out_sel = selected;
      lane_filter_run(lane, filter_node, &io);
      uint64_t passed = io.out_rows;
      if (profiling)
        filter_ns += lane_now_ns() - raw_started;
      if (passed > output->capacity - output->rows) {
        lane_error(error, capacity,
                   "rel lane: fused scan row bound exceeded");
        free(raw_arena);
        aigen_raw_tile_close(reader);
        return -1;
      }
      uint64_t previous_rows = output->rows;
      lane_compact_tile(output, &candidate_tile, selected, passed,
                        previous_rows, dead_output_mask);
      for (uint64_t index = 0; index < passed; ++index)
        output->selection[previous_rows + index] = previous_rows + index;
      output->rows += passed;
      total_passed += passed;
      raw_candidate_rows += candidate_count;
      continue;
    }
    memset(&io, 0, sizeof(io));
    io.in_rows = tile.rows;
    for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
      io.in_col[column] = tile.data[column];
      io.in_base[column] = tile.base;
    }
    io.out_sel = selected;
    if (profiling)
      filter_start = lane_now_ns();
    lane_filter_run(lane, filter_node, &io);
    uint64_t passed = io.out_rows;
    if (passed > output->capacity - output->rows) {
      lane_error(error, capacity, "rel lane: fused scan row bound exceeded");
      free(raw_arena);
      aigen_raw_tile_close(reader);
      return -1;
    }
    uint64_t previous_rows = output->rows;
    lane_compact_tile(output, &tile, selected, passed, previous_rows,
                      dead_output_mask | (lazy ? lazy_mask : 0));
    if (lazy) {
      aigen_raw_decode_target targets[AIGEN_REL_MAX_COLUMNS];
      uint32_t target_count = 0;
      for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
        if ((lazy_mask & (1ull << column)) == 0 ||
            (dead_output_mask & (1ull << column)) != 0)
          continue;
        size_t width = aigen_rel_type_width(scan_spec->out_types[column]);
        targets[target_count].column = column;
        targets[target_count].type = columns[column].type;
        targets[target_count].target =
            (unsigned char *)output->data[column] + previous_rows * width;
        target_count++;
      }
      if (target_count > 0 &&
          !aigen_raw_tile_decode_selected_multi(
              &tile, selected, passed, targets, target_count, 0, error,
              capacity)) {
        free(raw_arena);
        aigen_raw_tile_close(reader);
        return -1;
      }
      lazy_rows += tile.rows;
    }
    for (uint64_t index = 0; index < passed; ++index)
      output->selection[previous_rows + index] = previous_rows + index;
    output->rows += passed;
    total_rows += tile.rows;
    total_passed += passed;
    if (profiling)
      filter_ns += lane_now_ns() - filter_start;
  }
  free(raw_arena);
  aigen_raw_table *kept = aigen_raw_tile_take_table(reader);
  aigen_raw_tile_close(reader);
  if (kept)
    state->raw[scan_node] = kept;
  if (scan_profile) {
    scan_profile->input_rows = 0;
    scan_profile->output_rows = total_rows;
    scan_profile->mode = 1;
    scan_profile->fused = 1;
    scan_profile->elapsed_ns = parse_ns;
    scan_profile->lazy = lazy ? 1u : 0u;
    scan_profile->lazy_columns = lazy ? lazy_columns : 0u;
    scan_profile->lazy_rows = lazy_rows;
    scan_profile->lazy_compact = compact_lazy ? 1u : 0u;
    scan_profile->consumers = 1;
    scan_profile->skipped_columns = lane_mask_count(dead_scan_mask);
    scan_profile->raw_predicate = raw_mode ? 1u : 0u;
    scan_profile->raw_rows = raw_rows;
    scan_profile->raw_candidates = raw_candidate_rows;
    scan_profile->raw_eligible = raw_eligible ? 1u : 0u;
    scan_profile->raw_columns = raw_predicate_columns;
  }
  if (filter_profile) {
    filter_profile->node_index = filter_node;
    filter_profile->kind = AIGEN_REL_NODE_FILTER;
    filter_profile->input_rows = total_rows;
    filter_profile->output_rows = total_passed;
    filter_profile->elapsed_ns = filter_ns;
    filter_profile->mode = AIGEN_REL_FILTER_MODE_FUSED;
    filter_profile->selected_output = 1;
    filter_profile->fused = 1;
    const aigen_rel_host_filter *host_filter =
        (const aigen_rel_host_filter *)lane->host_filter[filter_node];
    filter_profile->filter_host_range =
        host_filter && host_filter->kind == AIGEN_REL_HOST_FILTER_RANGE ? 1u : 0u;
    filter_profile->filter_host_compare_simd =
        host_filter && aigen_rel_host_filter_vector_compare(host_filter) ? 1u : 0u;
  }
  return 1;
}

typedef struct {
  uint32_t scan;
  uint32_t filter_count;
  uint32_t filters[AIGEN_REL_MAX_NODES];
  uint32_t terminal;
  int join_stream_right;
} lane_chain;

#define AIGEN_REL_MAX_FANOUT_BRANCHES 4u

typedef struct {
  uint32_t filter_count;
  uint32_t filters[AIGEN_REL_MAX_NODES];
  uint32_t terminal;
} lane_fanout_branch;

typedef struct {
  uint32_t scan;
  uint32_t branch_count;
  uint32_t trigger;
  lane_fanout_branch branches[AIGEN_REL_MAX_FANOUT_BRANCHES];
} lane_fanout;

static uint32_t lane_collect_consumers(const aigen_rel_plan *plan,
                                       uint32_t producer, uint32_t *out,
                                       uint32_t capacity) {
  uint32_t count = 0;
  for (uint32_t node_index = 0; node_index < plan->node_count; ++node_index) {
    const aigen_rel_node *node = &plan->node[node_index];
    int consumes = 0;
    switch (node->kind) {
    case AIGEN_REL_NODE_FILTER:
      consumes = node->u.filter.input == producer;
      break;
    case AIGEN_REL_NODE_PROJECT:
      consumes = node->u.project.input == producer;
      break;
    case AIGEN_REL_NODE_JOIN:
      consumes = node->u.join.left == producer ||
                 node->u.join.right == producer;
      break;
    case AIGEN_REL_NODE_GROUP:
      consumes = node->u.group.input == producer;
      break;
    case AIGEN_REL_NODE_TOPN:
      consumes = node->u.topn.input == producer;
      break;
    case AIGEN_REL_NODE_SCAN:
      break;
    }
    if (!consumes)
      continue;
    if (out && count < capacity)
      out[count] = node_index;
    count++;
  }
  return count;
}

static uint32_t lane_scan_consumer_count(const aigen_rel_plan *plan,
                                         uint32_t scan_node) {
  return lane_collect_consumers(plan, scan_node, NULL, 0);
}

static uint32_t lane_unique_consumer(const aigen_rel_plan *plan,
                                     uint32_t producer, int *role_out);

static int lane_detect_fanout(const aigen_rel_plan *plan, uint32_t scan_node,
                              lane_fanout *fanout) {
  memset(fanout, 0, sizeof(*fanout));
  fanout->scan = scan_node;
  fanout->trigger = AIGEN_REL_INVALID;
  uint32_t consumers[AIGEN_REL_MAX_NODES];
  uint32_t consumer_count = lane_collect_consumers(
      plan, scan_node, consumers, AIGEN_REL_MAX_NODES);
  if (consumer_count < AIGEN_REL_SCAN_FANOUT_MIN_BRANCHES ||
      consumer_count > AIGEN_REL_MAX_FANOUT_BRANCHES)
    return 0;
  for (uint32_t index = 0; index < consumer_count; ++index) {
    uint32_t consumer = consumers[index];
    if (consumer >= plan->node_count)
      return 0;
    lane_fanout_branch branch;
    memset(&branch, 0, sizeof(branch));
    branch.terminal = AIGEN_REL_INVALID;
    const aigen_rel_node *node = &plan->node[consumer];
    if (node->kind == AIGEN_REL_NODE_GROUP &&
        node->u.group.input == scan_node) {
      branch.terminal = consumer;
    } else if (node->kind == AIGEN_REL_NODE_FILTER &&
               node->u.filter.input == scan_node) {
      uint32_t current = consumer;
      for (uint32_t depth = 0; depth < plan->node_count; ++depth) {
        if (branch.filter_count >= AIGEN_REL_MAX_NODES)
          return 0;
        branch.filters[branch.filter_count++] = current;
        int role = 0;
        uint32_t next = lane_unique_consumer(plan, current, &role);
        if (next == AIGEN_REL_INVALID || role != 0)
          return 0;
        const aigen_rel_node *next_node = &plan->node[next];
        if (next_node->kind == AIGEN_REL_NODE_GROUP &&
            next_node->u.group.input == current) {
          branch.terminal = next;
          break;
        }
        if (next_node->kind != AIGEN_REL_NODE_FILTER ||
            next_node->u.filter.input != current)
          return 0;
        current = next;
      }
    } else {
      return 0;
    }
    if (branch.terminal == AIGEN_REL_INVALID)
      return 0;
    for (uint32_t prior = 0; prior < fanout->branch_count; ++prior) {
      if (fanout->branches[prior].terminal == branch.terminal)
        return 0;
    }
    fanout->branches[fanout->branch_count++] = branch;
    if (fanout->trigger == AIGEN_REL_INVALID ||
        branch.terminal < fanout->trigger)
      fanout->trigger = branch.terminal;
  }
  return fanout->branch_count >= AIGEN_REL_SCAN_FANOUT_MIN_BRANCHES;
}

static uint64_t lane_scan_row_bound_estimate(const aigen_rel_plan *plan,
                                             uint32_t scan_node) {
  const aigen_rel_node *scan = &plan->node[scan_node];
  if (!scan->u.scan.path || scan->u.scan.field_count == 0)
    return 0;
  struct stat status;
  if (stat(scan->u.scan.path, &status) != 0 || status.st_size <= 0)
    return 0;
  return (uint64_t)status.st_size / scan->u.scan.field_count + 1u;
}

static int lane_chain_prefer(const aigen_rel_plan *plan,
                             const lane_chain *candidate,
                             const lane_chain *current) {
  if (candidate->join_stream_right == current->join_stream_right)
    return 0;
  uint64_t candidate_bound =
      lane_scan_row_bound_estimate(plan, candidate->scan);
  uint64_t current_bound =
      lane_scan_row_bound_estimate(plan, current->scan);
  return aigen_rel_policy_join_stream_order(candidate_bound, current_bound);
}

static uint32_t lane_unique_consumer(const aigen_rel_plan *plan,
                                     uint32_t producer, int *role_out) {
  uint32_t found = AIGEN_REL_INVALID;
  uint32_t consumers = 0;
  int role = 0;
  for (uint32_t node_index = 0; node_index < plan->node_count; ++node_index) {
    const aigen_rel_node *node = &plan->node[node_index];
    switch (node->kind) {
    case AIGEN_REL_NODE_FILTER:
      if (node->u.filter.input == producer) {
        found = node_index;
        consumers++;
        role = 0;
      }
      break;
    case AIGEN_REL_NODE_PROJECT:
      if (node->u.project.input == producer) {
        found = node_index;
        consumers++;
        role = 0;
      }
      break;
    case AIGEN_REL_NODE_JOIN:
      if (node->u.join.left == producer) {
        found = node_index;
        consumers++;
        role = 1;
      }
      if (node->u.join.right == producer) {
        found = node_index;
        consumers++;
        role = 2;
      }
      break;
    case AIGEN_REL_NODE_GROUP:
      if (node->u.group.input == producer) {
        found = node_index;
        consumers++;
        role = 0;
      }
      break;
    case AIGEN_REL_NODE_TOPN:
      if (node->u.topn.input == producer) {
        found = node_index;
        consumers++;
        role = 0;
      }
      break;
    case AIGEN_REL_NODE_SCAN:
      break;
    }
  }
  if (consumers != 1)
    return AIGEN_REL_INVALID;
  if (role_out)
    *role_out = role;
  return found;
}

static int lane_detect_chain(const aigen_rel_plan *plan, uint32_t scan_node,
                             lane_chain *chain) {
  memset(chain, 0, sizeof(*chain));
  chain->scan = scan_node;
  chain->terminal = AIGEN_REL_INVALID;
  uint32_t current = scan_node;
  for (uint32_t depth = 0; depth < plan->node_count; ++depth) {
    int role = 0;
    uint32_t consumer = lane_unique_consumer(plan, current, &role);
    if (consumer == AIGEN_REL_INVALID)
      return 0;
    const aigen_rel_node *node = &plan->node[consumer];
    if (node->kind == AIGEN_REL_NODE_FILTER) {
      if (role != 0 || node->u.filter.input != current ||
          chain->filter_count >= AIGEN_REL_MAX_NODES)
        return 0;
      chain->filters[chain->filter_count++] = consumer;
      current = consumer;
      continue;
    }
    if (node->kind == AIGEN_REL_NODE_GROUP) {
      if (role != 0 || node->u.group.input != current)
        return 0;
      chain->terminal = consumer;
      return 1;
    }
    if (node->kind == AIGEN_REL_NODE_JOIN && role == 1 &&
        node->u.join.left == current) {
      chain->terminal = consumer;
      chain->join_stream_right = 0;
      return 1;
    }
    if (node->kind == AIGEN_REL_NODE_JOIN && role == 2 &&
        node->u.join.right == current &&
        (node->u.join.kind == AIGEN_REL_JOIN_SEMI ||
         node->u.join.kind == AIGEN_REL_JOIN_ANTI)) {
      chain->terminal = consumer;
      chain->join_stream_right = 1;
      return 1;
    }
    return 0;
  }
  return 0;
}

typedef struct {
  aigen_rel_table *output;
  uint32_t *slots;
  size_t slots_bytes;
  int slots_mapped;
  uint64_t hash_capacity;
  int sorted;
  int cache_eligible;
  int host_only;
  uint32_t key_column;
  aigen_rel_type key_type;
  int has_prev;
  int64_t prev;
  uint64_t groups;
  uint64_t last_group;
  uint64_t elapsed_ns;
  uint32_t node_index;
  int having_active;
  int64_t having_constant;
  int having_pending;
  int32_t having_key;
  int64_t having_sum;
  struct lane_flow_group_bridge *flow_bridge;
  aigen_flow_io flow_io;
} lane_chain_group_state;

typedef struct {
  lane_join_hash hash;
  aigen_rel_table *output;
  uint64_t out_capacity;
  uint64_t elapsed_ns;
  uint32_t node_index;
  int host_probe;
  int merge_mode;
  uint64_t merge_right_row;
  int merge_have_key;
  int64_t merge_last_key;
  int multi2;
} lane_chain_join_state;

static int lane_group_cache_column(const aigen_rel_plan *plan,
                                   const aigen_rel_node *group,
                                   const aigen_rel_node *scan_spec,
                                   uint32_t *column_out,
                                   aigen_rel_type *type_out) {
  if (group->u.group.group_count != 1)
    return 0;
  uint32_t expr_index = group->u.group.group_key[0];
  if (expr_index >= plan->expr_count)
    return 0;
  const aigen_rel_expr *expr = &plan->expr[expr_index];
  if (expr->kind != AIGEN_REL_EXPR_COLUMN ||
      expr->column >= scan_spec->out_count)
    return 0;
  aigen_rel_type type = scan_spec->out_types[expr->column];
  if (type != AIGEN_REL_TYPE_I32 && type != AIGEN_REL_TYPE_DATE &&
      type != AIGEN_REL_TYPE_I64 && type != AIGEN_REL_TYPE_DEC2 &&
      type != AIGEN_REL_TYPE_DEC4 && type != AIGEN_REL_TYPE_DEC6)
    return 0;
  *column_out = expr->column;
  *type_out = type;
  return 1;
}

static int lane_chain_sorted_tile(const void *data, aigen_rel_type type,
                                  const uint64_t *selection, uint64_t rows,
                                  int *has_prev, int64_t *prev) {
  for (uint64_t index = 0; index < rows; ++index) {
    uint64_t row = selection ? selection[index] : index;
    int64_t value;
    if (type == AIGEN_REL_TYPE_I32 || type == AIGEN_REL_TYPE_DATE)
      value = ((const int32_t *)data)[row];
    else
      value = ((const int64_t *)data)[row];
    if (*has_prev && value < *prev)
      return 0;
    *prev = value;
    *has_prev = 1;
  }
  return 1;
}

static void lane_chain_apply_filters(
    aigen_rel_lane *lane, const aigen_rel_plan *plan, const lane_chain *chain,
    const aigen_rel_node *scan_spec, const aigen_raw_tile *tile,
    uint64_t sel_buffers[2][AIGEN_REL_SCAN_FILTER_TILE_ROWS],
    uint64_t *out_rows, const uint64_t **out_sel, int profiling,
    uint64_t *filter_in, uint64_t *filter_out, uint64_t *filter_ns) {
  (void)plan;
  uint64_t rows = tile->rows;
  const uint64_t *sel = NULL;
  uint32_t buffer = 0;
  for (uint32_t index = 0; index < chain->filter_count; ++index) {
    uint64_t input_rows = rows;
    aigen_rel_io io;
    memset(&io, 0, sizeof(io));
    io.in_rows = input_rows;
    for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
      io.in_col[column] = tile->data[column];
      io.in_base[column] = tile->base;
    }
    io.in_sel = sel;
    io.out_sel = sel_buffers[buffer];
    uint64_t started = profiling ? lane_now_ns() : 0;
    lane_filter_run(lane, chain->filters[index], &io);
    if (profiling)
      filter_ns[index] += lane_now_ns() - started;
    filter_in[index] += input_rows;
    filter_out[index] += io.out_rows;
    sel = sel_buffers[buffer];
    buffer ^= 1u;
    rows = io.out_rows;
  }
  *out_rows = rows;
  *out_sel = sel;
}

static int lane_group_having_emit(lane_chain_group_state *state_out) {
  if (state_out->having_sum > state_out->having_constant) {
    if (state_out->groups >= state_out->output->capacity) return -1;
    ((int32_t *)state_out->output->data[0])[state_out->groups] =
        state_out->having_key;
    ((int64_t *)state_out->output->data[1])[state_out->groups] =
        state_out->having_sum;
    state_out->groups++;
  }
  state_out->output->rows = state_out->groups;
  return 1;
}

static void lane_group_having_prepare(const aigen_rel_plan *plan,
                                      const aigen_rel_node *scan_spec,
                                      const aigen_rel_node *terminal,
                                      uint32_t terminal_index,
                                      lane_chain_group_state *state_out) {
  state_out->having_active = 0;
  if (!state_out->sorted || !state_out->host_only ||
      terminal->u.group.group_count != 1 ||
      terminal->u.group.aggregate_count != 1 ||
      terminal->u.group.aggregate[0].kind != AIGEN_REL_AGG_SUM) return;
  uint32_t key_expr = terminal->u.group.group_key[0];
  uint32_t agg_expr = terminal->u.group.aggregate[0].expr;
  if (key_expr >= plan->expr_count || agg_expr >= plan->expr_count) return;
  const aigen_rel_expr *key = &plan->expr[key_expr];
  const aigen_rel_expr *agg = &plan->expr[agg_expr];
  if (key->kind != AIGEN_REL_EXPR_COLUMN || agg->kind != AIGEN_REL_EXPR_COLUMN ||
      key->column >= scan_spec->out_count ||
      agg->column >= scan_spec->out_count) return;
  aigen_rel_type key_type = scan_spec->out_types[key->column];
  aigen_rel_type agg_type = scan_spec->out_types[agg->column];
  if ((key_type != AIGEN_REL_TYPE_I32 && key_type != AIGEN_REL_TYPE_DATE) ||
      agg_type == AIGEN_REL_TYPE_I32 || agg_type == AIGEN_REL_TYPE_DATE) return;
  uint32_t consumers = 0;
  uint32_t filter_node = AIGEN_REL_INVALID;
  for (uint32_t index = 0; index < plan->node_count; ++index) {
    const aigen_rel_node *node = &plan->node[index];
    uint32_t first = AIGEN_REL_INVALID;
    uint32_t second = AIGEN_REL_INVALID;
    if (node->kind == AIGEN_REL_NODE_FILTER) first = node->u.filter.input;
    else if (node->kind == AIGEN_REL_NODE_PROJECT) first = node->u.project.input;
    else if (node->kind == AIGEN_REL_NODE_GROUP) first = node->u.group.input;
    else if (node->kind == AIGEN_REL_NODE_TOPN) first = node->u.topn.input;
    else if (node->kind == AIGEN_REL_NODE_JOIN) {
      first = node->u.join.left;
      second = node->u.join.right;
    }
    if (first == terminal_index || second == terminal_index) {
      consumers++;
      if (node->kind == AIGEN_REL_NODE_FILTER) filter_node = index;
    }
  }
  if (consumers != 1u || filter_node == AIGEN_REL_INVALID) return;
  const aigen_rel_node *filter = &plan->node[filter_node];
  if (filter->u.filter.predicate >= plan->expr_count) return;
  const aigen_rel_expr *pred = &plan->expr[filter->u.filter.predicate];
  if (pred->kind != AIGEN_REL_EXPR_GT ||
      pred->left >= plan->expr_count || pred->right >= plan->expr_count) return;
  const aigen_rel_expr *left = &plan->expr[pred->left];
  const aigen_rel_expr *right = &plan->expr[pred->right];
  if (left->kind != AIGEN_REL_EXPR_COLUMN || left->column != 1u ||
      right->kind != AIGEN_REL_EXPR_CONST_I64) return;
  state_out->having_active = 1;
  state_out->having_constant = right->value;
}

static int lane_chain_group_having_apply(
    const aigen_rel_plan *plan, const aigen_rel_node *terminal,
    lane_chain_group_state *state_out, const aigen_raw_tile *tile,
    uint64_t rows, const uint64_t *sel) {
  uint32_t key_column = plan->expr[terminal->u.group.group_key[0]].column;
  uint32_t value_column =
      plan->expr[terminal->u.group.aggregate[0].expr].column;
  const int32_t *keys = (const int32_t *)tile->data[key_column];
  const int64_t *values = (const int64_t *)tile->data[value_column];
  int have = state_out->having_pending;
  int32_t pending_key = state_out->having_key;
  int64_t pending_sum = state_out->having_sum;
  for (uint64_t row = 0; row < rows; ++row) {
    uint64_t physical = sel ? sel[row] : row;
    int32_t key = keys[physical];
    int64_t value = values[physical];
    if (!have) {
      have = 1;
      pending_key = key;
      pending_sum = value;
      continue;
    }
    if (key != pending_key) {
      state_out->having_key = pending_key;
      state_out->having_sum = pending_sum;
      if (!lane_group_having_emit(state_out)) return -1;
      pending_key = key;
      pending_sum = value;
    } else {
      pending_sum = (int64_t)((uint64_t)pending_sum + (uint64_t)value);
    }
  }
  state_out->having_pending = have;
  state_out->having_key = pending_key;
  state_out->having_sum = pending_sum;
  return 1;
}

static int lane_chain_group_having_finish(lane_chain_group_state *state_out) {
  if (state_out->having_pending) {
    if (!lane_group_having_emit(state_out)) return -1;
    state_out->having_pending = 0;
  }
  return 1;
}

static int lane_chain_group_prepare(
    aigen_rel_lane *lane, const aigen_rel_plan *plan, aigen_rel_state *state,
    const aigen_rel_node *scan_spec, const aigen_rel_node *terminal,
    uint32_t terminal_index, const aigen_raw_tile *first_tile,
    uint64_t first_rows, const uint64_t *first_sel, uint64_t row_bound,
    uint64_t estimated_rows, int profiling, int allow_flow_bridge,
    lane_chain_group_state *state_out, char *error, size_t capacity) {
  memset(state_out, 0, sizeof(*state_out));
  state_out->output = &state->table[terminal_index];
  state_out->node_index = terminal_index;
  state_out->last_group = UINT64_MAX;
  if (allow_flow_bridge && lane->flow_group &&
      aigen_rel_flow_group_stream_init(lane->flow_group, terminal_index)) {
    state_out->flow_bridge = lane->flow_group;
    memset(&state_out->flow_io, 0, sizeof(state_out->flow_io));
    return 1;
  }
  state_out->host_only = aigen_rel_group_host_only(plan, terminal_index);
  uint64_t started = profiling ? lane_now_ns() : 0;
  state_out->cache_eligible = lane_group_cache_column(
      plan, terminal, scan_spec, &state_out->key_column, &state_out->key_type);
  if (state_out->cache_eligible && first_rows > 0) {
    int has_prev = 0;
    int64_t prev = 0;
    if (lane_chain_sorted_tile(first_tile->data[state_out->key_column],
                               state_out->key_type, first_sel, first_rows,
                               &has_prev, &prev))
      state_out->sorted = 1;
  }
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  aigen_rel_table view;
  memset(&view, 0, sizeof(view));
  view.column_count = scan_spec->out_count;
  for (uint32_t column = 0; column < scan_spec->out_count; ++column)
    view.base[column] = first_tile->base;
  for (uint32_t key = 0; key < terminal->u.group.group_count; ++key) {
    if (terminal->out_types[key] == AIGEN_REL_TYPE_STR)
      bases[key] =
          rel_expr_str_base(plan, terminal->u.group.group_key[key], &view);
  }
  if (!aigen_rel_table_alloc(state_out->output, terminal->out_types,
                             terminal->out_count, row_bound, bases, error,
                             capacity)) {
    if (profiling)
      state_out->elapsed_ns += lane_now_ns() - started;
    return -1;
  }
  state->table_owned[terminal_index] = 1;
  if (!state_out->sorted) {
    state_out->hash_capacity =
        aigen_rel_policy_group_buckets(estimated_rows);
    state_out->slots_bytes =
        (size_t)state_out->hash_capacity * sizeof(uint32_t);
    state_out->slots = aigen_rel_buffer_calloc(
        state_out->slots_bytes, &state_out->slots_mapped);
    if (!state_out->slots) {
      aigen_rel_table_release(state_out->output, terminal->out_count);
      state->table_owned[terminal_index] = 0;
      lane_error(error, capacity, "rel lane: group scratch allocation failed");
      if (profiling)
        state_out->elapsed_ns += lane_now_ns() - started;
      return -1;
    }
  } else {
    state_out->hash_capacity = 1;
  }
  lane_group_having_prepare(plan, scan_spec, terminal, terminal_index,
                            state_out);
  if (profiling)
    state_out->elapsed_ns += lane_now_ns() - started;
  return 1;
}

static int lane_chain_group_apply(aigen_rel_lane *lane,
                                  const aigen_rel_plan *plan,
                                  const aigen_rel_node *scan_spec,
                                  const aigen_rel_node *terminal,
                                  lane_chain_group_state *state_out,
                                  const aigen_raw_tile *tile, uint64_t rows,
                                  const uint64_t *sel, int profiling,
                                  char *error, size_t capacity) {
  if (rows == 0)
    return 1;
  if (state_out->flow_bridge) {
    const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
    for (uint32_t column = 0; column < scan_spec->out_count; ++column)
      bases[column] = tile->base;
    uint64_t started = profiling ? lane_now_ns() : 0;
    int status = aigen_rel_flow_group_stream_apply(
        state_out->flow_bridge, plan, state_out->node_index,
        scan_spec->out_types, tile->data, bases, sel, rows,
        &state_out->flow_io, error, capacity);
    if (profiling)
      state_out->elapsed_ns += lane_now_ns() - started;
    return status;
  }
  if (state_out->sorted &&
      !lane_chain_sorted_tile(tile->data[state_out->key_column],
                              state_out->key_type, sel, rows,
                              &state_out->has_prev, &state_out->prev))
    return 0;
  if (state_out->having_active) {
    uint64_t started = profiling ? lane_now_ns() : 0;
    int ok = lane_chain_group_having_apply(plan, terminal, state_out, tile,
                                           rows, sel);
    if (profiling) state_out->elapsed_ns += lane_now_ns() - started;
    if (!ok) {
      lane_error(error, capacity, "rel lane: host group output overflow");
      return -1;
    }
    return 1;
  }
  if (state_out->host_only) {
    const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
    for (uint32_t column = 0; column < scan_spec->out_count; ++column)
      bases[column] = tile->base;
    uint64_t started = profiling ? lane_now_ns() : 0;
    int ok;
    if (lane_group_single_numeric(plan, terminal)) {
      ok = lane_host_group_single_rows(
          plan, terminal, scan_spec->out_types,
          (const void *const *)tile->data, sel, rows, state_out->output,
          state_out->slots, state_out->hash_capacity, state_out->sorted, 0, 0,
          &state_out->groups);
    } else {
      ok = lane_host_group_rows(
          plan, terminal, scan_spec->out_types,
          (const void *const *)tile->data, bases, sel, rows,
          state_out->output, state_out->slots, state_out->hash_capacity,
          state_out->sorted, &state_out->groups);
    }
    if (profiling)
      state_out->elapsed_ns += lane_now_ns() - started;
    if (!ok) {
      lane_error(error, capacity, "rel lane: host group output overflow");
      return -1;
    }
    state_out->output->rows = state_out->groups;
    return 1;
  }
  aigen_rel_io io;
  memset(&io, 0, sizeof(io));
  io.in_rows = rows;
  io.in_sel = sel;
  for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
    io.in_col[column] = tile->data[column];
    io.in_base[column] = tile->base;
  }
  for (uint32_t column = 0; column < terminal->out_count; ++column)
    io.out_col[column] = state_out->output->data[column];
  io.group_slots = state_out->slots;
  io.group_mask = state_out->hash_capacity - 1u;
  io.group_cache = (uint64_t)state_out->sorted;
  io.group_last = state_out->last_group;
  io.out_rows = state_out->groups;
  uint64_t started = profiling ? lane_now_ns() : 0;
  lane->group[state_out->node_index](&io);
  if (profiling)
    state_out->elapsed_ns += lane_now_ns() - started;
  if (io.out_rows > state_out->output->capacity) {
    lane_error(error, capacity, "rel lane: group exceeded output capacity");
    return -1;
  }
  state_out->groups = io.out_rows;
  state_out->last_group = io.group_last;
  state_out->output->rows = state_out->groups;
  return 1;
}

static void lane_chain_group_release(lane_chain_group_state *state_out,
                                     const aigen_rel_node *terminal,
                                     aigen_rel_state *state,
                                     uint32_t terminal_index) {
  aigen_rel_buffer_free(state_out->slots, state_out->slots_bytes,
                        state_out->slots_mapped);
  if (state->table_owned[terminal_index]) {
    aigen_rel_table_release(&state->table[terminal_index],
                            terminal->out_count);
    state->table_owned[terminal_index] = 0;
  }
  memset(state_out, 0, sizeof(*state_out));
}

static int lane_chain_join_merge_prepare(
    const aigen_rel_plan *plan, const aigen_rel_node *terminal,
    const aigen_rel_table *right, const lane_host_join *host_join,
    const aigen_raw_tile *first_tile, const uint64_t *first_sel,
    uint64_t first_rows, lane_chain_join_state *state_out) {
  if (!plan || !terminal || !right || !host_join || !first_tile ||
      terminal->kind != AIGEN_REL_NODE_JOIN ||
      terminal->u.join.kind != AIGEN_REL_JOIN_INNER ||
      terminal->u.join.key_count != 1 ||
      host_join->kind != AIGEN_REL_JOIN_INNER || right->rows == 0 ||
      terminal->u.join.right_key[0] >= plan->expr_count)
    return 0;
  const aigen_rel_expr *right_key =
      &plan->expr[terminal->u.join.right_key[0]];
  if (right_key->kind != AIGEN_REL_EXPR_COLUMN ||
      right_key->column >= right->column_count ||
      !right->data[right_key->column] ||
      !lane_join_key_supported(right->types[right_key->column]))
    return 0;
  if (host_join->left_key_column >= AIGEN_REL_MAX_COLUMNS ||
      !first_tile->data[host_join->left_key_column])
    return 0;
  int64_t previous = lane_join_key_value(right, right_key->column, 0);
  for (uint64_t row = 1; row < right->rows; ++row) {
    int64_t value = lane_join_key_value(right, right_key->column, row);
    if (value <= previous)
      return 0;
    previous = value;
  }
  const void *key_data = first_tile->data[host_join->left_key_column];
  int have_last = 0;
  int64_t last_key = 0;
  for (uint64_t row = 0; row < first_rows; ++row) {
    uint64_t physical = first_sel ? first_sel[row] : row;
    int64_t key = host_join->wide
                      ? ((const int64_t *)key_data)[physical]
                      : (int64_t)((const int32_t *)key_data)[physical];
    if (have_last && key < last_key)
      return 0;
    last_key = key;
    have_last = 1;
  }
  state_out->merge_mode = 1;
  state_out->merge_right_row = 0;
  state_out->merge_have_key = 0;
  state_out->merge_last_key = 0;
  return 1;
}

static int lane_chain_join_direct_prepare(
    const aigen_rel_plan *plan, const aigen_rel_node *terminal,
    const aigen_rel_table *right, const lane_host_join *host_join,
    const aigen_raw_tile *first_tile, const uint64_t *first_sel,
    uint64_t first_rows, uint64_t estimated_probe_rows,
    lane_join_hash *hash) {
  if (!plan || !terminal || !right || !host_join || !first_tile ||
      terminal->kind != AIGEN_REL_NODE_JOIN ||
      terminal->u.join.kind != AIGEN_REL_JOIN_INNER ||
      terminal->u.join.key_count != 1 ||
      host_join->kind != AIGEN_REL_JOIN_INNER || right->rows == 0 ||
      right->rows > UINT16_MAX || estimated_probe_rows <= right->rows ||
      terminal->u.join.right_key[0] >= plan->expr_count)
    return 0;
  const aigen_rel_expr *right_key =
      &plan->expr[terminal->u.join.right_key[0]];
  if (right_key->kind != AIGEN_REL_EXPR_COLUMN ||
      right_key->column >= right->column_count ||
      !right->data[right_key->column] ||
      !lane_join_key_supported(right->types[right_key->column]))
    return 0;
  if (host_join->left_key_column >= AIGEN_REL_MAX_COLUMNS ||
      !first_tile->data[host_join->left_key_column])
    return 0;
  int64_t min_value = lane_join_key_value(right, right_key->column, 0);
  int64_t max_value = min_value;
  for (uint64_t row = 1; row < right->rows; ++row) {
    int64_t value = lane_join_key_value(right, right_key->column, row);
    if (value < min_value)
      min_value = value;
    if (value > max_value)
      max_value = value;
  }
  uint64_t span = (uint64_t)max_value - (uint64_t)min_value + 1u;
  if (!aigen_rel_policy_join_domain_admit(right->rows, estimated_probe_rows,
                                          span))
    return 0;
  memset(hash, 0, sizeof(*hash));
  hash->capacity = span;
  hash->slots_bytes = (size_t)span * sizeof(uint16_t);
  hash->next_bytes = (size_t)right->rows * sizeof(uint16_t);
  hash->slots = aigen_rel_buffer_calloc(hash->slots_bytes,
                                        &hash->slots_mapped);
  hash->next = aigen_rel_buffer_alloc(hash->next_bytes, &hash->next_mapped);
  if (!hash->slots || !hash->next) {
    lane_join_hash_free(hash);
    return 0;
  }
  uint16_t *heads = (uint16_t *)hash->slots;
  uint16_t *next = (uint16_t *)hash->next;
  uint16_t *counts = calloc((size_t)span, sizeof(*counts));
  if (!counts) {
    lane_join_hash_free(hash);
    return 0;
  }
  for (uint64_t row = 0; row < right->rows; ++row) {
    int64_t key = lane_join_key_value(right, right_key->column, row);
    uint64_t slot = (uint64_t)key - (uint64_t)min_value;
    next[row] = heads[slot];
    heads[slot] = (uint16_t)(row + 1u);
    uint16_t length = (uint16_t)(counts[slot] + 1u);
    counts[slot] = length;
    if (length > hash->max_chain)
      hash->max_chain = length;
  }
  free(counts);
  if (first_rows > 0) {
    uint64_t sample = first_rows < 256u ? first_rows : 256u;
    uint64_t matched = 0;
    const void *key_data = first_tile->data[host_join->left_key_column];
    for (uint64_t row = 0; row < sample; ++row) {
      uint64_t physical = first_sel ? first_sel[row] : row;
      int64_t key = host_join->wide
                        ? ((const int64_t *)key_data)[physical]
                        : (int64_t)((const int32_t *)key_data)[physical];
      if (key >= min_value && key <= max_value &&
          heads[(uint64_t)key - (uint64_t)min_value] != 0)
        matched++;
    }
    if (matched > sample / 3u) {
      lane_join_hash_free(hash);
      return 0;
    }
  }
  hash->direct_mode = 1;
  hash->direct_min = min_value;
  hash->direct_max = max_value;
  return 1;
}

static int lane_join_2key_hash_build(const aigen_rel_plan *plan,
                                     const aigen_rel_node *node,
                                     const aigen_rel_table *right,
                                     lane_join_hash *hash) {
  uint32_t rcol[2];
  for (uint32_t k = 0; k < 2u; ++k)
    rcol[k] = plan->expr[node->u.join.right_key[k]].column;
  const int32_t *r0 = (const int32_t *)right->data[rcol[0]];
  const int32_t *r1 = (const int32_t *)right->data[rcol[1]];
  uint64_t cap = 16u;
  while (cap < right->rows * 2u + 1u)
    cap <<= 1;
  memset(hash, 0, sizeof(*hash));
  hash->capacity = cap;
  hash->slots_bytes = (size_t)cap * sizeof(uint32_t);
  hash->next_bytes = (size_t)right->rows * sizeof(uint32_t);
  hash->slots = calloc((size_t)cap, sizeof(uint32_t));
  hash->next = right->rows ? malloc((size_t)right->rows * sizeof(uint32_t))
                           : NULL;
  if (!hash->slots || (right->rows && !hash->next)) {
    lane_join_hash_free(hash);
    return 0;
  }
  uint64_t mask = cap - 1u;
  for (uint64_t row = 0; row < right->rows; ++row) {
    uint64_t physical = right->selection ? right->selection[row] : row;
    uint64_t h = ((uint64_t)(uint32_t)r0[physical] *
                  0x9e3779b97f4a7c15ull) ^
                 (uint64_t)(uint32_t)r1[physical];
    h ^= h >> 29;
    h *= 0xbf58476d1ce4e5b9ull;
    h ^= h >> 31;
    uint64_t slot = h & mask;
    hash->next[row] = hash->slots[slot];
    hash->slots[slot] = (uint32_t)(row + 1u);
  }
  for (uint64_t slot = 0; slot < cap; ++slot) {
    uint64_t len = 0;
    uint32_t entry = hash->slots[slot];
    while (entry) {
      len++;
      entry = hash->next[entry - 1u];
    }
    if (len > hash->max_chain)
      hash->max_chain = len;
  }
  return 1;
}

static int lane_join_2key_chain_apply(const aigen_rel_plan *plan,
                                      const aigen_rel_node *terminal,
                                      lane_chain_join_state *state_out,
                                      const aigen_rel_table *right,
                                      const aigen_raw_tile *tile, uint64_t rows,
                                      const uint64_t *sel) {
  uint32_t lcol[2], rcol[2];
  for (uint32_t k = 0; k < 2u; ++k) {
    lcol[k] = plan->expr[terminal->u.join.left_key[k]].column;
    rcol[k] = plan->expr[terminal->u.join.right_key[k]].column;
  }
  const int32_t *l0 = (const int32_t *)tile->data[lcol[0]];
  const int32_t *l1 = (const int32_t *)tile->data[lcol[1]];
  const int32_t *r0 = (const int32_t *)right->data[rcol[0]];
  const int32_t *r1 = (const int32_t *)right->data[rcol[1]];
  uint64_t mask = state_out->hash.capacity - 1u;
  uint64_t out_row = state_out->output->rows;
  for (uint64_t row = 0; row < rows; ++row) {
    uint64_t physical = sel ? sel[row] : row;
    uint32_t k0 = (uint32_t)l0[physical];
    uint32_t k1 = (uint32_t)l1[physical];
    uint64_t h = ((uint64_t)k0 * 0x9e3779b97f4a7c15ull) ^ (uint64_t)k1;
    h ^= h >> 29;
    h *= 0xbf58476d1ce4e5b9ull;
    h ^= h >> 31;
    uint32_t entry = state_out->hash.slots[h & mask];
    while (entry) {
      uint64_t build_row = (uint64_t)entry - 1u;
      uint64_t bphys =
          right->selection ? right->selection[build_row] : build_row;
      if ((uint32_t)r0[bphys] == k0 && (uint32_t)r1[bphys] == k1) {
        for (uint32_t c = 0; c < terminal->out_count; ++c) {
          uint32_t side = terminal->u.join.out_side[c];
          uint32_t col = terminal->u.join.out_column[c];
          const void *src = side == 0 ? tile->data[col] : right->data[col];
          uint64_t srow = side == 0 ? physical : bphys;
          size_t width = aigen_rel_type_width(terminal->out_types[c]);
          memcpy((char *)state_out->output->data[c] + out_row * width,
                 (const char *)src + srow * width, width);
        }
        out_row++;
      }
      entry = state_out->hash.next[entry - 1u];
    }
  }
  state_out->output->rows = out_row;
  return 1;
}

static int lane_chain_join_prepare(
    aigen_rel_lane *lane, const aigen_rel_plan *plan, aigen_rel_state *state,
    const aigen_rel_node *terminal, uint32_t terminal_index,
    const aigen_raw_tile *first_tile, const uint64_t *first_sel,
    uint64_t first_rows, uint64_t row_bound, uint64_t estimated_probe_rows,
    int profiling, lane_chain_join_state *state_out, char *error,
    size_t capacity) {
  memset(state_out, 0, sizeof(*state_out));
  state_out->node_index = terminal_index;
  const aigen_rel_table *right = &state->table[terminal->u.join.right];
  uint64_t started = profiling ? lane_now_ns() : 0;
  int merge = 0;
  int direct = 0;
  if (terminal->u.join.kind == AIGEN_REL_JOIN_INNER &&
      lane->host_probe[terminal_index]) {
    const lane_host_join *host_join =
        (const lane_host_join *)lane->host_probe[terminal_index];
    merge = lane_chain_join_merge_prepare(plan, terminal, right, host_join,
                                          first_tile, first_sel, first_rows,
                                          state_out);
    if (!merge)
      direct = lane_chain_join_direct_prepare(
          plan, terminal, right, host_join, first_tile, first_sel, first_rows,
          estimated_probe_rows, &state_out->hash);
  }
  if (lane_join_2key_host_supported(plan, terminal_index)) {
    if (!lane_join_2key_hash_build(plan, terminal, right,
                                   &state_out->hash))
      return -1;
    state_out->multi2 = 1;
  } else if (!merge && !direct &&
             !lane_join_hash_build(lane, plan, terminal_index, right,
                                   estimated_probe_rows, &state_out->hash,
                                   error, capacity)) {
    return -1;
  }
  uint64_t out_capacity = 0;
  if (terminal->u.join.kind == AIGEN_REL_JOIN_INNER ||
      terminal->u.join.kind == AIGEN_REL_JOIN_LEFT) {
    uint64_t fanout = state_out->hash.max_chain
                          ? state_out->hash.max_chain
                          : 1u;
    if (row_bound > UINT64_MAX / fanout) {
      lane_join_hash_free(&state_out->hash);
      lane_error(error, capacity, "rel lane: join output overflow");
      return -1;
    }
    out_capacity = row_bound * fanout;
  } else {
    out_capacity = row_bound;
  }
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  if (terminal->u.join.kind == AIGEN_REL_JOIN_INNER ||
      terminal->u.join.kind == AIGEN_REL_JOIN_LEFT) {
    for (uint32_t column = 0; column < terminal->out_count; ++column) {
      uint32_t side = terminal->u.join.out_side[column];
      uint32_t source = terminal->u.join.out_column[column];
      bases[column] =
          side == 0
              ? first_tile->base
              : (right->base[source] ? right->base[source] : "");
    }
  } else {
    for (uint32_t column = 0; column < terminal->out_count; ++column)
      bases[column] = first_tile->base;
  }
  state_out->output = &state->table[terminal_index];
  if (!aigen_rel_table_alloc(state_out->output, terminal->out_types,
                             terminal->out_count, out_capacity, bases, error,
                             capacity)) {
    lane_join_hash_free(&state_out->hash);
    if (profiling)
      state_out->elapsed_ns += lane_now_ns() - started;
    return -1;
  }
  state->table_owned[terminal_index] = 1;
  state_out->out_capacity = out_capacity;
  if (profiling)
    state_out->elapsed_ns += lane_now_ns() - started;
  return 1;
}

static int lane_chain_join_apply(aigen_rel_lane *lane,
                                 const aigen_rel_plan *plan,
                                 const aigen_rel_node *scan_spec,
                                 const aigen_rel_node *terminal,
                                 lane_chain_join_state *state_out,
                                 const aigen_rel_table *right,
                                 const aigen_raw_tile *tile, uint64_t rows,
                                 const uint64_t *sel, int profiling,
                                 char *error, size_t capacity) {
  if (rows == 0)
    return 1;
  aigen_rel_io io;
  memset(&io, 0, sizeof(io));
  io.in_rows = rows;
  io.in_sel = sel;
  io.build_rows = right->rows;
  io.build_sel = right->selection;
  for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
    io.in_col[column] = tile->data[column];
    io.in_base[column] = tile->base;
  }
  for (uint32_t column = 0; column < right->column_count; ++column) {
    io.build_col[column] = right->data[column];
    io.build_base[column] = right->base[column];
  }
  for (uint32_t column = 0; column < terminal->out_count; ++column)
    io.out_col[column] = state_out->output->data[column];
  io.hash_slots = state_out->hash.slots;
  io.build_next = state_out->hash.next;
  io.hash_mask = state_out->hash.capacity - 1u;
  io.join_filter = state_out->hash.filter;
  io.join_filter_word_mask = state_out->hash.filter_word_mask;
  io.out_rows = state_out->output->rows;
  uint64_t started = profiling ? lane_now_ns() : 0;
  if (state_out->multi2) {
    if (!lane_join_2key_chain_apply(plan, terminal, state_out,
                                    right, tile, rows, sel))
      return -1;
    if (profiling)
      state_out->elapsed_ns += lane_now_ns() - started;
    state_out->host_probe = 1;
    return 1;
  }
  int merge_violation = 0;
  if (state_out->merge_mode) {
    const lane_host_join *host_join =
        (const lane_host_join *)lane->host_probe[state_out->node_index];
    if (host_join && host_join->kind == AIGEN_REL_JOIN_INNER)
      merge_violation = !lane_host_join_apply_merge(
          host_join, &io, &state_out->merge_right_row,
          &state_out->merge_have_key, &state_out->merge_last_key);
    else
      lane->join_probe[state_out->node_index](&io);
  } else if (state_out->hash.direct_mode) {
    const lane_host_join *host_join =
        (const lane_host_join *)lane->host_probe[state_out->node_index];
    if (host_join && host_join->kind == AIGEN_REL_JOIN_INNER)
      lane_host_join_apply_direct(
          host_join, &io, (const uint16_t *)state_out->hash.slots,
          (const uint16_t *)state_out->hash.next,
          state_out->hash.direct_min, state_out->hash.direct_max);
    else
      lane->join_probe[state_out->node_index](&io);
  } else if (lane->host_probe[state_out->node_index] &&
             lane_host_join_admit_sample(
                 (const lane_host_join *)lane->host_probe[state_out->node_index],
                 &io)) {
    const lane_host_join *host_join =
        (const lane_host_join *)lane->host_probe[state_out->node_index];
    if (host_join->kind == AIGEN_REL_JOIN_INNER)
      lane_host_join_apply(host_join, &io);
    else if (host_join->kind == AIGEN_REL_JOIN_LEFT)
      lane_host_join_apply_left(host_join, &io);
    else
      lane_host_join_apply_semi(host_join, &io);
  } else {
    if (!lane_join_probe_ensure(lane, plan, state_out->node_index, error,
                                capacity))
      return -1;
    lane->join_probe[state_out->node_index](&io);
  }
  if (profiling)
    state_out->elapsed_ns += lane_now_ns() - started;
  if (merge_violation)
    return 0;
  if (io.out_rows > state_out->out_capacity) {
    lane_error(error, capacity, "rel lane: join exceeded output capacity");
    return -1;
  }
  state_out->output->rows = io.out_rows;
  return 1;
}

static void lane_chain_join_release(lane_chain_join_state *state_out,
                                    const aigen_rel_node *terminal,
                                    aigen_rel_state *state,
                                    uint32_t terminal_index) {
  if (state->table_owned[terminal_index]) {
    aigen_rel_table_release(&state->table[terminal_index], terminal->out_count);
    state->table_owned[terminal_index] = 0;
  }
  lane_join_hash_free(&state_out->hash);
  memset(state_out, 0, sizeof(*state_out));
}

static int lane_chain_join_swap_merge_prepare(
    const aigen_rel_plan *plan, const aigen_rel_node *terminal,
    const aigen_rel_table *left, const lane_host_join *host_join,
    const aigen_raw_tile *first_tile, const uint64_t *first_sel,
    uint64_t first_rows, lane_chain_join_state *state_out) {
  if (!plan || !terminal || !left || !host_join || !first_tile ||
      terminal->kind != AIGEN_REL_NODE_JOIN ||
      (terminal->u.join.kind != AIGEN_REL_JOIN_SEMI &&
       terminal->u.join.kind != AIGEN_REL_JOIN_ANTI) ||
      terminal->u.join.key_count != 1 ||
      (host_join->kind != AIGEN_REL_JOIN_SEMI &&
       host_join->kind != AIGEN_REL_JOIN_ANTI) ||
      left->rows == 0 ||
      terminal->u.join.left_key[0] >= plan->expr_count)
    return 0;
  const aigen_rel_expr *left_key =
      &plan->expr[terminal->u.join.left_key[0]];
  if (left_key->kind != AIGEN_REL_EXPR_COLUMN ||
      left_key->column >= left->column_count || !left->data[left_key->column] ||
      !lane_join_key_supported(left->types[left_key->column]) ||
      host_join->left_key_column >= AIGEN_REL_MAX_COLUMNS ||
      host_join->right_key_column >= AIGEN_REL_MAX_COLUMNS ||
      !first_tile->data[host_join->right_key_column])
    return 0;
  int64_t previous = lane_join_key_value(left, left_key->column, 0);
  for (uint64_t row = 1; row < left->rows; ++row) {
    int64_t value = lane_join_key_value(left, left_key->column, row);
    if (value <= previous)
      return 0;
    previous = value;
  }
  const void *key_data = first_tile->data[host_join->right_key_column];
  int have_last = 0;
  int64_t last_key = 0;
  for (uint64_t row = 0; row < first_rows; ++row) {
    uint64_t physical = first_sel ? first_sel[row] : row;
    int64_t key = host_join->wide
                      ? ((const int64_t *)key_data)[physical]
                      : (int64_t)((const int32_t *)key_data)[physical];
    if (have_last && key < last_key)
      return 0;
    last_key = key;
    have_last = 1;
  }
  state_out->merge_mode = 1;
  state_out->merge_right_row = 0;
  state_out->merge_have_key = 0;
  state_out->merge_last_key = 0;
  return 1;
}

static int lane_chain_join_swap_prepare(
    aigen_rel_lane *lane, const aigen_rel_plan *plan, aigen_rel_state *state,
    const aigen_rel_node *terminal, uint32_t terminal_index,
    const aigen_rel_table *left, const aigen_raw_tile *first_tile,
    const uint64_t *first_sel, uint64_t first_rows,
    uint64_t estimated_probe_rows, int profiling,
    lane_chain_join_state *state_out, uint8_t **flags_out, char *error,
    size_t capacity) {
  memset(state_out, 0, sizeof(*state_out));
  state_out->node_index = terminal_index;
  *flags_out = NULL;
  uint64_t started = profiling ? lane_now_ns() : 0;
  if (left->rows > (uint64_t)(SIZE_MAX - 1u)) {
    lane_error(error, capacity, "rel lane: swapped join flag overflow");
    return -1;
  }
  uint8_t *flags = calloc((size_t)left->rows + 1u, sizeof(uint8_t));
  if (!flags) {
    lane_error(error, capacity, "rel lane: swapped join flag allocation failed");
    return -1;
  }
  int merge = 0;
  if ((terminal->u.join.kind == AIGEN_REL_JOIN_SEMI ||
       terminal->u.join.kind == AIGEN_REL_JOIN_ANTI) &&
      lane->host_probe[terminal_index])
    merge = lane_chain_join_swap_merge_prepare(
        plan, terminal, left,
        (const lane_host_join *)lane->host_probe[terminal_index], first_tile,
        first_sel, first_rows, state_out);
  if (!merge) {
    aigen_rel_kernel_fn build_kernel =
        aigen_rel_join_host_build(plan, terminal_index, 1)
            ? NULL
            : lane->join_build_swap[terminal_index];
    if (!lane_join_hash_build_plan(
            build_kernel, plan, terminal_index, 1, left, estimated_probe_rows,
            lane->host_probe[terminal_index] != NULL, &state_out->hash, error,
            capacity)) {
      free(flags);
      return -1;
    }
  }
  const char *bases[AIGEN_REL_MAX_COLUMNS] = {0};
  for (uint32_t column = 0; column < terminal->out_count; ++column)
    bases[column] = left->base[column];
  state_out->output = &state->table[terminal_index];
  if (!aigen_rel_table_alloc(state_out->output, terminal->out_types,
                             terminal->out_count, left->rows, bases, error,
                             capacity)) {
    lane_join_hash_free(&state_out->hash);
    free(flags);
    if (profiling)
      state_out->elapsed_ns += lane_now_ns() - started;
    return -1;
  }
  state->table_owned[terminal_index] = 1;
  state_out->out_capacity = left->rows;
  *flags_out = flags;
  if (profiling)
    state_out->elapsed_ns += lane_now_ns() - started;
  return 1;
}

static int lane_chain_join_swap_apply(
    aigen_rel_lane *lane, const aigen_rel_node *scan_spec,
    const aigen_rel_node *terminal, lane_chain_join_state *state_out,
    const aigen_rel_table *left, const aigen_raw_tile *tile, uint64_t rows,
    const uint64_t *sel, uint8_t *flags, int profiling) {
  if (rows == 0)
    return 1;
  aigen_rel_io io;
  memset(&io, 0, sizeof(io));
  io.in_rows = rows;
  io.in_sel = sel;
  io.build_rows = left->rows;
  io.build_sel = left->selection;
  for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
    io.in_col[column] = tile->data[column];
    io.in_base[column] = tile->base;
  }
  for (uint32_t column = 0; column < left->column_count; ++column) {
    io.build_col[column] = left->data[column];
    io.build_base[column] = left->base[column];
  }
  io.hash_slots = state_out->hash.slots;
  io.build_next = state_out->hash.next;
  io.hash_mask = state_out->hash.capacity - 1u;
  io.join_filter = state_out->hash.filter;
  io.join_filter_word_mask = state_out->hash.filter_word_mask;
  io.match_flags = flags;
  (void)terminal;
  uint64_t started = profiling ? lane_now_ns() : 0;
  int merge_violation = 0;
  if (state_out->merge_mode) {
    const lane_host_join *join =
        (const lane_host_join *)lane->host_probe[state_out->node_index];
    if (join && (join->kind == AIGEN_REL_JOIN_SEMI ||
                 join->kind == AIGEN_REL_JOIN_ANTI))
      merge_violation = !lane_host_join_apply_swap_merge(
          join, &io, left->rows, &state_out->merge_right_row,
          &state_out->merge_have_key, &state_out->merge_last_key);
    else
      merge_violation = 1;
  } else if (lane->host_probe[state_out->node_index]) {
    lane_host_join_apply_swap(
        (const lane_host_join *)lane->host_probe[state_out->node_index], &io);
  } else {
    lane->join_probe_swap[state_out->node_index](&io);
  }
  if (profiling)
    state_out->elapsed_ns += lane_now_ns() - started;
  if (merge_violation)
    return 0;
  return 1;
}

static void lane_chain_join_swap_release(
    lane_chain_join_state *state_out, const aigen_rel_node *terminal,
    aigen_rel_state *state, uint32_t terminal_index, uint8_t *flags) {
  lane_join_hash_free(&state_out->hash);
  free(flags);
  if (state->table_owned[terminal_index]) {
    aigen_rel_table_release(&state->table[terminal_index],
                            terminal->out_count);
    state->table_owned[terminal_index] = 0;
  }
  memset(state_out, 0, sizeof(*state_out));
}

static void lane_chain_join_swap_finish(
    const aigen_rel_node *terminal, const aigen_rel_table *left,
    aigen_rel_table *output, const uint8_t *flags, int profiling,
    uint64_t *elapsed_ns) {
  uint64_t started = profiling ? lane_now_ns() : 0;
  int keep_matched = terminal->u.join.kind == AIGEN_REL_JOIN_SEMI;
  uint64_t out_row = 0;
  for (uint64_t row = 0; row < left->rows; ++row) {
    int matched = flags[row] != 0;
    if (matched != keep_matched)
      continue;
    uint64_t physical = left->selection ? left->selection[row] : row;
    for (uint32_t column = 0; column < terminal->out_count; ++column)
      aigen_rel_copy_cell(left->types[column], left->data[column], physical,
                          output->data[column], out_row);
    out_row++;
  }
  output->rows = out_row;
  if (profiling)
    *elapsed_ns += lane_now_ns() - started;
}

static void lane_chain_fill_scan_filters(
    const aigen_rel_lane *lane, aigen_rel_profile *profile,
    const lane_chain *chain, uint64_t total_rows,
    uint64_t parse_ns, const uint64_t *filter_in,
    const uint64_t *filter_out, const uint64_t *filter_ns) {
  if (!profile)
    return;
  aigen_rel_node_profile *scan = &profile->node[chain->scan];
  scan->node_index = chain->scan;
  scan->kind = AIGEN_REL_NODE_SCAN;
  scan->input_rows = 0;
  scan->output_rows = total_rows;
  scan->mode = 2;
  scan->fused = 1;
  scan->elapsed_ns = parse_ns;
  for (uint32_t index = 0; index < chain->filter_count; ++index) {
    uint32_t node_index = chain->filters[index];
    aigen_rel_node_profile *filter = &profile->node[node_index];
    const aigen_rel_host_filter *host_filter = lane->host_filter[node_index];
    filter->node_index = node_index;
    filter->kind = AIGEN_REL_NODE_FILTER;
    filter->input_rows = filter_in[index];
    filter->output_rows = filter_out[index];
    filter->mode = 3;
    filter->selected_output = 0;
    filter->fused = 1;
    filter->elapsed_ns = filter_ns[index];
    filter->filter_host_range =
        host_filter &&
                host_filter->kind == AIGEN_REL_HOST_FILTER_RANGE
            ? 1u
            : 0u;
    filter->filter_host_compare_simd =
        host_filter && aigen_rel_host_filter_vector_compare(host_filter) ? 1u : 0u;
  }
}

static aigen_rel_raw_program *lane_raw_chain_compile(
    const aigen_rel_plan *plan, const aigen_rel_node *scan_spec,
    const lane_chain *chain) {
  if (chain->filter_count == 0)
    return NULL;
  aigen_rel_raw_program *programs =
      calloc(chain->filter_count, sizeof(*programs));
  if (!programs)
    return NULL;
  for (uint32_t index = 0; index < chain->filter_count; ++index) {
    uint32_t filter_node = chain->filters[index];
    if (filter_node >= plan->node_count ||
        !aigen_rel_raw_compile(
            plan, scan_spec, plan->node[filter_node].u.filter.predicate,
            &programs[index])) {
      free(programs);
      return NULL;
    }
  }
  return programs;
}

typedef struct {
  int active;
  uint32_t column;
  uint32_t build_node;
  uint32_t build_column;
  int64_t min_value;
  int64_t max_value;
  uint64_t words;
} lane_runtime_filter;

static int lane_runtime_filter_prepare(
    const aigen_rel_plan *plan, const aigen_rel_state *state,
    const aigen_rel_node *terminal, const lane_chain *chain,
    const aigen_rel_node *scan_spec, uint64_t probe_rows,
    lane_runtime_filter *filter) {
  memset(filter, 0, sizeof(*filter));
  if (!plan || !state || !terminal || !chain || !scan_spec ||
      terminal->kind != AIGEN_REL_NODE_JOIN || terminal->u.join.key_count != 1 ||
      (terminal->u.join.kind != AIGEN_REL_JOIN_INNER &&
       terminal->u.join.kind != AIGEN_REL_JOIN_SEMI &&
       terminal->u.join.kind != AIGEN_REL_JOIN_ANTI))
    return 0;
  int swap = chain->join_stream_right;
  uint32_t build_node = swap ? terminal->u.join.left : terminal->u.join.right;
  uint32_t scan_expr = swap ? terminal->u.join.right_key[0]
                            : terminal->u.join.left_key[0];
  uint32_t build_expr = swap ? terminal->u.join.left_key[0]
                             : terminal->u.join.right_key[0];
  if (build_node >= plan->node_count || scan_expr >= plan->expr_count ||
      build_expr >= plan->expr_count)
    return 0;
  const aigen_rel_expr *scan_key = &plan->expr[scan_expr];
  const aigen_rel_expr *build_key = &plan->expr[build_expr];
  if (scan_key->kind != AIGEN_REL_EXPR_COLUMN ||
      build_key->kind != AIGEN_REL_EXPR_COLUMN ||
      scan_key->column >= scan_spec->out_count ||
      scan_spec->out_types[scan_key->column] != AIGEN_REL_TYPE_I32)
    return 0;
  uint32_t side_node = swap ? terminal->u.join.right : terminal->u.join.left;
  if (side_node >= plan->node_count ||
      build_key->column >= plan->node[side_node].out_count ||
      plan->node[side_node].out_types[build_key->column] !=
          AIGEN_REL_TYPE_I32)
    return 0;
  const aigen_rel_table *build = &state->table[build_node];
  if (build->rows == 0 || build_key->column >= build->column_count ||
      !build->data[build_key->column] || build->rows > probe_rows / 4u)
    return 0;
  int64_t min_value = lane_join_key_value(build, build_key->column, 0);
  int64_t max_value = min_value;
  for (uint64_t row = 1; row < build->rows; ++row) {
    int64_t value = lane_join_key_value(build, build_key->column, row);
    if (value < min_value)
      min_value = value;
    if (value > max_value)
      max_value = value;
  }
  uint64_t span = (uint64_t)(max_value - min_value) + 1u;
  if (!aigen_rel_policy_join_runtime_filter_admit(
          build->rows, probe_rows, span))
    return 0;
  filter->active = 1;
  filter->column = scan_key->column;
  filter->build_node = build_node;
  filter->build_column = build_key->column;
  filter->min_value = min_value;
  filter->max_value = max_value;
  filter->words = (span + 63u) / 64u;
  return 1;
}

static void lane_runtime_filter_fill(const lane_runtime_filter *filter,
                                     const aigen_rel_table *build,
                                     uint64_t *bits) {
  memset(bits, 0, (size_t)filter->words * sizeof(uint64_t));
  for (uint64_t row = 0; row < build->rows; ++row) {
    int64_t key = lane_join_key_value(build, filter->build_column, row);
    uint64_t offset = (uint64_t)(key - filter->min_value);
    bits[offset >> 6] |= UINT64_C(1) << (offset & 63u);
  }
}

static int lane_raw_chain_alloc(const aigen_rel_node *scan_spec,
                                uint64_t live_mask,
                                void *buffers[AIGEN_REL_MAX_COLUMNS],
                                void **arena_out, uint64_t runtime_words,
                                uint64_t **runtime_bits_out, char *error,
                                size_t capacity) {
  size_t offsets[AIGEN_REL_MAX_COLUMNS] = {0};
  size_t total = 0;
  if (runtime_bits_out)
    *runtime_bits_out = NULL;
  for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
    if ((live_mask & (1ull << column)) == 0)
      continue;
    size_t width = aigen_rel_type_width(scan_spec->out_types[column]);
    if (width == 0 || AIGEN_REL_SCAN_FILTER_TILE_ROWS > SIZE_MAX / width) {
      lane_error(error, capacity, "rel lane: raw buffer overflow");
      return 0;
    }
    offsets[column] = total;
    total += (size_t)AIGEN_REL_SCAN_FILTER_TILE_ROWS * width;
    total = (total + 7u) & ~(size_t)7u;
  }
  size_t runtime_bytes = 0;
  if (runtime_words > SIZE_MAX / sizeof(uint64_t)) {
    lane_error(error, capacity, "rel lane: runtime filter overflow");
    return 0;
  }
  runtime_bytes = (size_t)runtime_words * sizeof(uint64_t);
  if (runtime_bytes > SIZE_MAX - total - 64u) {
    lane_error(error, capacity, "rel lane: runtime filter overflow");
    return 0;
  }
  size_t total_bytes = total + runtime_bytes;
  if (total_bytes == 0) {
    *arena_out = NULL;
    return 1;
  }
  void *arena = malloc(total_bytes);
  if (!arena) {
    lane_error(error, capacity, "rel lane: raw buffer allocation failed");
    return 0;
  }
  *arena_out = arena;
  for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
    if ((live_mask & (1ull << column)) != 0)
      buffers[column] = (unsigned char *)arena + offsets[column];
  }
  if (runtime_bits_out && runtime_bytes > 0)
    *runtime_bits_out = (uint64_t *)((unsigned char *)arena + total);
  return 1;
}

static int lane_chain_raw_tile(
    aigen_rel_lane *lane, const aigen_rel_plan *plan,
    const aigen_rel_node *scan_spec, const aigen_raw_column *columns,
    const lane_chain *chain, uint64_t live_mask,
    void *buffers[AIGEN_REL_MAX_COLUMNS],
    uint64_t sel_buffers[2][AIGEN_REL_SCAN_FILTER_TILE_ROWS],
    const aigen_raw_tile *tile, aigen_raw_tile *effective, uint64_t *rows_out,
    const uint64_t **sel_out, int profiling, uint64_t *parse_ns,
    uint64_t *filter_in, uint64_t *filter_out, uint64_t *filter_ns,
    char *error, size_t capacity) {
  uint64_t raw_started = profiling ? lane_now_ns() : 0;
  for (uint32_t column = 0; column < scan_spec->out_count; ++column) {
    if ((live_mask & (1ull << column)) == 0)
      continue;
    if (!aigen_raw_tile_decode_selected(tile, column, columns[column].type,
                                        NULL, tile->rows, buffers[column], 0,
                                        error, capacity))
      return 0;
  }
  memset(effective, 0, sizeof(*effective));
  effective->rows = tile->rows;
  effective->base = tile->base;
  effective->data = (const void *const *)buffers;
  if (profiling)
    *parse_ns += lane_now_ns() - raw_started;
  lane_chain_apply_filters(lane, plan, chain, scan_spec, effective,
                           sel_buffers, rows_out, sel_out, profiling,
                           filter_in, filter_out, filter_ns);
  return 1;
}

static int lane_chain_execute(aigen_rel_lane *lane,
                              const aigen_rel_plan *plan,
                              aigen_rel_state *state,
                              const lane_chain *chain,
                              uint64_t scan_live_mask,
                              aigen_rel_profile *profile, char *error,
                              size_t capacity) {
  const aigen_rel_node *scan_spec = &plan->node[chain->scan];
  const aigen_rel_node *terminal = &plan->node[chain->terminal];
  if (scan_spec->out_count < AIGEN_REL_SCAN_OPERATOR_MIN_COLUMNS)
    return 0;
  if (terminal->kind == AIGEN_REL_NODE_JOIN &&
      aigen_rel_join_host_only(plan, chain->terminal))
    return 0;
  aigen_raw_column columns[AIGEN_REL_MAX_COLUMNS];
  if (!aigen_rel_build_raw_columns(scan_spec, columns)) {
    lane_error(error, capacity, "rel lane: invalid scan node");
    return -1;
  }
  uint64_t dead_scan_mask =
      lane_row_mask(scan_spec->out_count) & ~scan_live_mask;
  uint64_t lazy_mask =
      lane_filter_lazy_mask(plan, chain->scan, chain->filters,
                            chain->filter_count) &
      ~dead_scan_mask;
  uint32_t lazy_columns = lane_mask_count(lazy_mask);
  aigen_raw_tile_reader *reader = NULL;
  if (!aigen_raw_tile_open_provider(
          scan_spec->u.scan.path, columns, scan_spec->u.scan.column_count,
          scan_spec->u.scan.field_count, AIGEN_REL_SCAN_FILTER_TILE_ROWS,
          &lane->scan_pool->provider, &reader, error, capacity))
    return -1;
  if (dead_scan_mask &&
      !aigen_raw_tile_skip_columns(reader, dead_scan_mask, error, capacity)) {
    aigen_raw_tile_close(reader);
    return -1;
  }
  uint64_t row_bound = aigen_raw_tile_row_bound(reader);
  if (!aigen_rel_policy_scan_operator_fuse(row_bound)) {
    aigen_raw_tile_close(reader);
    return 0;
  }
  int profiling = profile != NULL;
  uint64_t parse_ns = 0;
  uint64_t filter_in[AIGEN_REL_MAX_NODES] = {0};
  uint64_t filter_out[AIGEN_REL_MAX_NODES] = {0};
  uint64_t filter_ns[AIGEN_REL_MAX_NODES] = {0};
  uint64_t sel_buffers[2][AIGEN_REL_SCAN_FILTER_TILE_ROWS];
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
  uint64_t first_rows = 0;
  const uint64_t *first_sel = NULL;
  lane_chain_apply_filters(lane, plan, chain, scan_spec, &tile, sel_buffers,
                           &first_rows, &first_sel, profiling, filter_in,
                           filter_out, filter_ns);
  uint64_t estimated_rows = row_bound;
  uint64_t consumed = aigen_raw_tile_consumed_bytes(reader);
  uint64_t total_bytes = aigen_raw_tile_bytes(reader);
  if (consumed > 0 && tile.rows > 0 && total_bytes > 0) {
    uint64_t scaled = total_bytes * tile.rows;
    estimated_rows = (scaled + consumed - 1u) / consumed;
    if (estimated_rows < tile.rows)
      estimated_rows = tile.rows;
    if (estimated_rows > row_bound)
      estimated_rows = row_bound;
  }

  uint64_t estimated_terminal_rows = estimated_rows;
  if (tile.rows > 0) {
    uint64_t scaled_terminal = estimated_rows * first_rows;
    estimated_terminal_rows =
        (scaled_terminal + tile.rows - 1u) / tile.rows;
    if (estimated_terminal_rows < first_rows)
      estimated_terminal_rows = first_rows;
    if (estimated_terminal_rows > row_bound)
      estimated_terminal_rows = row_bound;
  }
  uint64_t row_bytes = 0;
  for (uint32_t column = 0; column < scan_spec->out_count; ++column)
    row_bytes += aigen_rel_type_width(scan_spec->out_types[column]);
  if (!aigen_rel_policy_scan_operator_admit(
          scan_spec->out_count, tile.rows, first_rows,
          estimated_terminal_rows, row_bytes)) {
    aigen_raw_tile_close(reader);
    return 0;
  }
  lane_runtime_filter runtime_filter;
  int runtime_active = lane_runtime_filter_prepare(
      plan, state, terminal, chain, scan_spec, estimated_rows,
      &runtime_filter);
  aigen_rel_raw_program *raw_programs =
      lane_raw_chain_compile(plan, scan_spec, chain);
  aigen_raw_filter raw_combined;
  memset(&raw_combined, 0, sizeof(raw_combined));
  int raw_supported = raw_programs != NULL;
  if (raw_supported) {
    for (uint32_t index = 0; index < chain->filter_count; ++index) {
      if (!raw_programs[index].fast_filter_supported ||
          raw_combined.leaf_count +
                  raw_programs[index].fast_filter.leaf_count >
              AIGEN_RAW_FILTER_MAX_LEAVES) {
        raw_supported = 0;
        break;
      }
      for (uint32_t leaf = 0;
           leaf < raw_programs[index].fast_filter.leaf_count; ++leaf)
        raw_combined.leaf[raw_combined.leaf_count++] =
            raw_programs[index].fast_filter.leaf[leaf];
    }
  }
  if (!raw_supported)
    memset(&raw_combined, 0, sizeof(raw_combined));
  uint64_t raw_predicate_mask = 0;
  for (uint32_t index = 0; index < chain->filter_count; ++index) {
    uint32_t filter_node = chain->filters[index];
    if (filter_node < plan->node_count)
      lane_expr_column_mask(plan,
                            plan->node[filter_node].u.filter.predicate,
                            &raw_predicate_mask);
  }
  uint32_t raw_predicate_columns = lane_mask_count(raw_predicate_mask);
  int raw_eligible = raw_supported;
  int raw_mode = runtime_active ||
                 (raw_eligible && aigen_rel_policy_scan_raw_admit(
                                      raw_supported, raw_predicate_columns,
                                      tile.rows, first_rows));
  if (!raw_mode) {
    free(raw_programs);
    raw_programs = NULL;
  }
  int lazy = !raw_mode && aigen_rel_policy_scan_lazy_admit(
                              lazy_columns, scan_spec->out_count, tile.rows,
                              first_rows);
  int compact_lazy =
      lazy && aigen_rel_policy_scan_lazy_compact_admit(
                  lazy_columns, scan_spec->out_count, tile.rows, first_rows);
  uint64_t raw_live_mask = 0;
  void *raw_buffers[AIGEN_REL_MAX_COLUMNS] = {0};
  void *raw_arena = NULL;
  uint64_t raw_rows = 0;
  uint64_t raw_candidate_rows = 0;
  uint64_t raw_input_seen = aigen_raw_tile_input_rows(reader);
  unsigned char *lazy_storage = NULL;
  void *lazy_buffers[AIGEN_REL_MAX_COLUMNS] = {0};
  size_t lazy_stride = AIGEN_REL_SCAN_FILTER_TILE_ROWS * sizeof(int64_t);
  if (lazy) {
    if (compact_lazy) {
      /* Compact lazy skips deferred fields in the scan buffer; reuse the
       * reader-owned column storage as the single decode buffer instead of
       * allocating a second lazy_storage lifetime. */
      for (uint32_t column = 0; column < scan_spec->out_count; ++column)
        if ((lazy_mask & (1ull << column)) != 0)
          lazy_buffers[column] = (void *)tile.data[column];
      if (!aigen_raw_tile_set_lazy_compact(reader, lazy_mask, error,
                                            capacity)) {
        free(raw_arena);
        free(raw_programs);
        aigen_raw_tile_close(reader);
        return -1;
      }
    } else {
      lazy_storage = malloc((size_t)lazy_columns * lazy_stride);
      if (!lazy_storage) {
        lane_error(error, capacity, "rel lane: lazy tile allocation failed");
        aigen_raw_tile_close(reader);
        return -1;
      }
      lane_lazy_buffer_map(lazy_mask, lazy_storage, lazy_stride, lazy_buffers);
      if (!aigen_raw_tile_set_lazy(reader, lazy_mask, error, capacity)) {
        free(raw_arena);
        free(raw_programs);
        free(lazy_storage);
        aigen_raw_tile_close(reader);
        return -1;
      }
    }
  }
  uint64_t lazy_rows = 0;
  if (raw_mode) {
    raw_live_mask = lane_row_mask(scan_spec->out_count) & scan_live_mask;
    uint64_t *runtime_bits = NULL;
    if (!lane_raw_chain_alloc(
            scan_spec, raw_live_mask, raw_buffers, &raw_arena,
            runtime_active ? runtime_filter.words : 0, &runtime_bits, error,
            capacity)) {
      free(raw_arena);
      free(raw_programs);
      aigen_raw_tile_close(reader);
      return -1;
    }
    if (runtime_active && runtime_bits) {
      lane_runtime_filter_fill(
          &runtime_filter, &state->table[runtime_filter.build_node],
          runtime_bits);
      raw_combined.runtime_bits = runtime_bits;
      raw_combined.runtime_min = runtime_filter.min_value;
      raw_combined.runtime_max = runtime_filter.max_value;
      raw_combined.runtime_column = (uint8_t)runtime_filter.column;
      raw_combined.runtime_active = 1;
    }
    if (!aigen_raw_tile_set_filter(reader, &raw_combined, error, capacity)) {
      free(raw_arena);
      free(raw_programs);
      aigen_raw_tile_close(reader);
      return -1;
    }
  }

  if (terminal->kind == AIGEN_REL_NODE_JOIN && chain->join_stream_right) {
    const aigen_rel_table *left = &state->table[terminal->u.join.left];
    lane_chain_join_state join_state;
    uint8_t *flags = NULL;
    if (lane_chain_join_swap_prepare(
            lane, plan, state, terminal, chain->terminal, left, &tile,
            first_sel, first_rows, estimated_terminal_rows, profiling,
            &join_state, &flags, error, capacity) < 0) {
      free(raw_arena);
      free(raw_programs);
      free(lazy_storage);
      aigen_raw_tile_close(reader);
      return -1;
    }
    uint64_t total_rows = tile.rows;
    uint64_t total_terminal_rows = first_rows;
    int status = lane_chain_join_swap_apply(
        lane, scan_spec, terminal, &join_state, left, &tile, first_rows,
        first_sel, flags, profiling);
    if (status <= 0) {
      lane_chain_join_swap_release(&join_state, terminal, state,
                                   chain->terminal, flags);
      free(raw_arena);
      free(raw_programs);
      free(lazy_storage);
      aigen_raw_tile_close(reader);
      return status < 0 ? -1 : 0;
    }
    for (;;) {
      parse_start = profiling ? lane_now_ns() : 0;
      got = aigen_raw_tile_next(reader, &tile, error, capacity);
      if (profiling)
        parse_ns += lane_now_ns() - parse_start;
      if (got < 0) {
        lane_chain_join_swap_release(&join_state, terminal, state,
                                     chain->terminal, flags);
        free(raw_arena);
        free(raw_programs);
        free(lazy_storage);
        aigen_raw_tile_close(reader);
        return -1;
      }
      uint64_t input_delta = 0;
      if (raw_mode) {
        uint64_t input_now = aigen_raw_tile_input_rows(reader);
        input_delta = input_now - raw_input_seen;
        raw_input_seen = input_now;
        total_rows += input_delta;
        raw_rows += input_delta;
      }
      if (got == 0)
        break;
      uint64_t rows = 0;
      const uint64_t *sel = NULL;
      aigen_raw_tile effective = tile;
      const void *effective_data[AIGEN_REL_MAX_COLUMNS];
      if (raw_mode) {
        if (!lane_chain_raw_tile(
              lane, plan, scan_spec, columns, chain, raw_live_mask,
              raw_buffers, sel_buffers, &tile, &effective, &rows, &sel,
              profiling, &parse_ns, filter_in, filter_out, filter_ns, error,
              capacity)) {
          lane_chain_join_swap_release(&join_state, terminal, state,
                                       chain->terminal, flags);
          free(raw_arena);
          free(raw_programs);
          free(lazy_storage);
          aigen_raw_tile_close(reader);
          return -1;
        }
        raw_candidate_rows += tile.rows;
        if (chain->filter_count > 0 && input_delta > tile.rows)
          filter_in[0] += input_delta - tile.rows;
      } else {
        lane_chain_apply_filters(lane, plan, chain, scan_spec, &tile,
                                 sel_buffers, &rows, &sel, profiling,
                                 filter_in, filter_out, filter_ns);
        if (lazy) {
          if (!lane_lazy_decode_sparse(&tile, columns, lazy_mask, sel, rows,
                                       lazy_buffers, error, capacity)) {
            lane_chain_join_swap_release(&join_state, terminal, state,
                                         chain->terminal, flags);
            free(raw_arena);
            free(raw_programs);
            free(lazy_storage);
            aigen_raw_tile_close(reader);
            return -1;
          }
          for (uint32_t column = 0; column < scan_spec->out_count; ++column)
            effective_data[column] =
                (lazy_mask & (1ull << column)) != 0
                    ? lazy_buffers[column]
                    : tile.data[column];
          effective.data = effective_data;
          lazy_rows += tile.rows;
        }
      }
      if (!raw_mode)
        total_rows += tile.rows;
      total_terminal_rows += rows;
      status = lane_chain_join_swap_apply(
          lane, scan_spec, terminal, &join_state, left, &effective, rows, sel,
          flags, profiling);
      if (status <= 0) {
        lane_chain_join_swap_release(&join_state, terminal, state,
                                     chain->terminal, flags);
        free(raw_arena);
        free(raw_programs);
        free(lazy_storage);
        aigen_raw_tile_close(reader);
        return status < 0 ? -1 : 0;
      }
    }
    aigen_raw_table *kept = aigen_raw_tile_take_table(reader);
    aigen_raw_tile_close(reader);
    if (kept)
      state->raw[chain->scan] = kept;
    lane_chain_join_swap_finish(terminal, left, join_state.output, flags,
                                profiling, &join_state.elapsed_ns);
    uint64_t output_rows = join_state.output->rows;
    uint64_t build_rows = left->rows;
    uint64_t buckets = join_state.hash.capacity;
    lane_join_hash_free(&join_state.hash);
    free(flags);
    free(raw_arena);
    free(raw_programs);
    free(lazy_storage);
    if (profile) {
      lane_chain_fill_scan_filters(lane, profile, chain, total_rows, parse_ns,
                                   filter_in, filter_out, filter_ns);
      profile->node[chain->scan].lazy = lazy ? 1u : 0u;
      profile->node[chain->scan].lazy_columns = lazy ? lazy_columns : 0u;
      profile->node[chain->scan].lazy_rows = lazy_rows;
      profile->node[chain->scan].lazy_compact = compact_lazy ? 1u : 0u;
      profile->node[chain->scan].consumers = 1;
      profile->node[chain->scan].skipped_columns =
          lane_mask_count(dead_scan_mask);
      profile->node[chain->scan].raw_predicate =
          (raw_mode && !runtime_active) ? 1u : 0u;
      profile->node[chain->scan].scan_runtime_filter =
          runtime_active ? 1u : 0u;
      profile->node[chain->scan].raw_rows = raw_rows;
      profile->node[chain->scan].raw_candidates = raw_candidate_rows;
      profile->node[chain->scan].raw_eligible = raw_eligible ? 1u : 0u;
      profile->node[chain->scan].raw_columns = raw_predicate_columns;
      aigen_rel_node_profile *node_profile = &profile->node[chain->terminal];
      node_profile->node_index = chain->terminal;
      node_profile->kind = AIGEN_REL_NODE_JOIN;
      node_profile->input_rows = total_terminal_rows;
      node_profile->output_rows = output_rows;
      node_profile->build_rows = build_rows;
      node_profile->probe_rows = total_terminal_rows;
      node_profile->buckets = buckets;
      node_profile->join_sorted_merge = join_state.merge_mode ? 1u : 0u;
      node_profile->join_host_probe =
          join_state.merge_mode ? 0u
                                : (lane->host_probe[chain->terminal] ? 1u : 0u);
      node_profile->mode = 2;
      node_profile->fused = 1;
      node_profile->elapsed_ns = join_state.elapsed_ns;
    }
    return 1;
  }

  if (terminal->kind == AIGEN_REL_NODE_GROUP) {
    lane_chain_group_state group_state;
    if (lane_chain_group_prepare(lane, plan, state, scan_spec, terminal,
                                 chain->terminal, &tile, first_rows, first_sel,
                                 row_bound, estimated_terminal_rows, profiling,
                                 1, &group_state, error, capacity) < 0) {
      free(raw_arena);
      free(raw_programs);
      free(lazy_storage);
      aigen_raw_tile_close(reader);
      return -1;
    }
    uint64_t total_rows = tile.rows;
    uint64_t total_terminal_rows = first_rows;
    int status = lane_chain_group_apply(lane, plan, scan_spec, terminal,
                                        &group_state, &tile, first_rows,
                                        first_sel, profiling, error, capacity);
    if (status < 0) {
      lane_chain_group_release(&group_state, terminal, state,
                               chain->terminal);
      free(raw_arena);
      free(raw_programs);
      free(lazy_storage);
      aigen_raw_tile_close(reader);
      return -1;
    }
    if (status == 0) {
      lane_chain_group_release(&group_state, terminal, state,
                               chain->terminal);
      free(raw_arena);
      free(raw_programs);
      free(lazy_storage);
      aigen_raw_tile_close(reader);
      return 0;
    }
    for (;;) {
      parse_start = profiling ? lane_now_ns() : 0;
      got = aigen_raw_tile_next(reader, &tile, error, capacity);
      if (profiling)
        parse_ns += lane_now_ns() - parse_start;
      if (got < 0) {
        lane_chain_group_release(&group_state, terminal, state,
                                 chain->terminal);
        free(raw_arena);
        free(raw_programs);
        free(lazy_storage);
        aigen_raw_tile_close(reader);
        return -1;
      }
      uint64_t input_delta = 0;
      if (raw_mode) {
        uint64_t input_now = aigen_raw_tile_input_rows(reader);
        input_delta = input_now - raw_input_seen;
        raw_input_seen = input_now;
        total_rows += input_delta;
        raw_rows += input_delta;
      }
      if (got == 0)
        break;
      uint64_t rows = 0;
      const uint64_t *sel = NULL;
      aigen_raw_tile effective = tile;
      const void *effective_data[AIGEN_REL_MAX_COLUMNS];
      if (raw_mode) {
        if (!lane_chain_raw_tile(
              lane, plan, scan_spec, columns, chain, raw_live_mask,
              raw_buffers, sel_buffers, &tile, &effective, &rows, &sel,
              profiling, &parse_ns, filter_in, filter_out, filter_ns, error,
              capacity)) {
          lane_chain_group_release(&group_state, terminal, state,
                                   chain->terminal);
          free(raw_arena);
          free(raw_programs);
          free(lazy_storage);
          aigen_raw_tile_close(reader);
          return -1;
        }
        raw_candidate_rows += tile.rows;
        if (chain->filter_count > 0 && input_delta > tile.rows)
          filter_in[0] += input_delta - tile.rows;
      } else {
        lane_chain_apply_filters(lane, plan, chain, scan_spec, &tile,
                                 sel_buffers, &rows, &sel, profiling,
                                 filter_in, filter_out, filter_ns);
        if (lazy) {
          if (!lane_lazy_decode_sparse(&tile, columns, lazy_mask, sel, rows,
                                       lazy_buffers, error, capacity)) {
            lane_chain_group_release(&group_state, terminal, state,
                                     chain->terminal);
            free(raw_arena);
            free(raw_programs);
            free(lazy_storage);
            aigen_raw_tile_close(reader);
            return -1;
          }
          for (uint32_t column = 0; column < scan_spec->out_count; ++column)
            effective_data[column] =
                (lazy_mask & (1ull << column)) != 0
                    ? lazy_buffers[column]
                    : tile.data[column];
          effective.data = effective_data;
          lazy_rows += tile.rows;
        }
      }
      if (!raw_mode)
        total_rows += tile.rows;
      total_terminal_rows += rows;
      status = lane_chain_group_apply(lane, plan, scan_spec, terminal,
                                      &group_state, &effective, rows, sel,
                                      profiling, error, capacity);
      if (status < 0) {
        lane_chain_group_release(&group_state, terminal, state,
                                 chain->terminal);
        free(raw_arena);
        free(raw_programs);
        free(lazy_storage);
        aigen_raw_tile_close(reader);
        return -1;
      }
      if (status == 0) {
        lane_chain_group_release(&group_state, terminal, state,
                                 chain->terminal);
        free(raw_arena);
        free(raw_programs);
        free(lazy_storage);
        aigen_raw_tile_close(reader);
        return 0;
      }
    }
    if (group_state.having_active &&
        !lane_chain_group_having_finish(&group_state)) {
      lane_chain_group_release(&group_state, terminal, state,
                               chain->terminal);
      free(raw_arena);
      free(raw_programs);
      free(lazy_storage);
      aigen_raw_tile_close(reader);
      return 0;
    }
    if (group_state.flow_bridge) {
      int finished = aigen_rel_flow_group_stream_finish(
          group_state.flow_bridge, plan, chain->terminal, &group_state.flow_io,
          &state->table[chain->terminal], error, capacity);
      if (finished <= 0) {
        lane_chain_group_release(&group_state, terminal, state,
                                 chain->terminal);
        free(raw_arena);
        free(raw_programs);
        free(lazy_storage);
        aigen_raw_tile_close(reader);
        return finished < 0 ? -1 : 0;
      }
      state->table_owned[chain->terminal] = 1;
      group_state.groups = state->table[chain->terminal].rows;
    }
    aigen_raw_table *kept = aigen_raw_tile_take_table(reader);
    aigen_raw_tile_close(reader);
    if (kept)
      state->raw[chain->scan] = kept;
    aigen_rel_buffer_free(group_state.slots, group_state.slots_bytes,
                          group_state.slots_mapped);
    free(raw_arena);
    free(raw_programs);
    free(lazy_storage);
    if (profile) {
      lane_chain_fill_scan_filters(lane, profile, chain, total_rows, parse_ns,
                                   filter_in, filter_out, filter_ns);
      profile->node[chain->scan].lazy = lazy ? 1u : 0u;
      profile->node[chain->scan].lazy_columns = lazy ? lazy_columns : 0u;
      profile->node[chain->scan].lazy_rows = lazy_rows;
      profile->node[chain->scan].lazy_compact = compact_lazy ? 1u : 0u;
      profile->node[chain->scan].consumers = 1;
      profile->node[chain->scan].skipped_columns =
          lane_mask_count(dead_scan_mask);
      profile->node[chain->scan].raw_predicate =
          (raw_mode && !runtime_active) ? 1u : 0u;
      profile->node[chain->scan].scan_runtime_filter =
          runtime_active ? 1u : 0u;
      profile->node[chain->scan].raw_rows = raw_rows;
      profile->node[chain->scan].raw_candidates = raw_candidate_rows;
      profile->node[chain->scan].raw_eligible = raw_eligible ? 1u : 0u;
      profile->node[chain->scan].raw_columns = raw_predicate_columns;
      aigen_rel_node_profile *node_profile = &profile->node[chain->terminal];
      node_profile->node_index = chain->terminal;
      node_profile->kind = AIGEN_REL_NODE_GROUP;
      node_profile->input_rows = total_terminal_rows;
      node_profile->output_rows = group_state.groups;
      node_profile->buckets =
          group_state.sorted ? 0 : group_state.hash_capacity;
      node_profile->mode = group_state.sorted ? 1u : 0u;
      node_profile->group_host = group_state.host_only ? 1u : 0u;
      node_profile->group_flow_bridge = group_state.flow_bridge ? 1u : 0u;
      node_profile->fused = 1;
      node_profile->elapsed_ns = group_state.elapsed_ns;
    }
    return 1;
  }

  const aigen_rel_table *right = &state->table[terminal->u.join.right];
  lane_chain_join_state join_state;
  if (lane_chain_join_prepare(lane, plan, state, terminal, chain->terminal,
                              &tile, first_sel, first_rows, row_bound,
                              estimated_terminal_rows, profiling, &join_state,
                              error, capacity) < 0) {
    free(raw_arena);
    free(raw_programs);
    free(lazy_storage);
    aigen_raw_tile_close(reader);
    return -1;
  }
  uint64_t total_rows = tile.rows;
  uint64_t total_terminal_rows = first_rows;
  int status = lane_chain_join_apply(lane, plan, scan_spec, terminal, &join_state,
                                     right, &tile, first_rows, first_sel,
                                     profiling, error, capacity);
  if (status <= 0) {
    lane_chain_join_release(&join_state, terminal, state, chain->terminal);
    free(raw_arena);
    free(raw_programs);
    free(lazy_storage);
    aigen_raw_tile_close(reader);
    return status < 0 ? -1 : 0;
  }
  for (;;) {
    parse_start = profiling ? lane_now_ns() : 0;
    got = aigen_raw_tile_next(reader, &tile, error, capacity);
    if (profiling)
      parse_ns += lane_now_ns() - parse_start;
    if (got < 0) {
      lane_join_hash_free(&join_state.hash);
      free(raw_arena);
      free(raw_programs);
      free(lazy_storage);
      aigen_raw_tile_close(reader);
      return -1;
    }
    uint64_t input_delta = 0;
    if (raw_mode) {
      uint64_t input_now = aigen_raw_tile_input_rows(reader);
      input_delta = input_now - raw_input_seen;
      raw_input_seen = input_now;
      total_rows += input_delta;
      raw_rows += input_delta;
    }
    if (got == 0)
      break;
    uint64_t rows = 0;
    const uint64_t *sel = NULL;
    aigen_raw_tile effective = tile;
    const void *effective_data[AIGEN_REL_MAX_COLUMNS];
    if (raw_mode) {
      if (!lane_chain_raw_tile(
              lane, plan, scan_spec, columns, chain, raw_live_mask,
              raw_buffers, sel_buffers, &tile, &effective, &rows, &sel,
              profiling, &parse_ns, filter_in, filter_out, filter_ns, error,
              capacity)) {
        lane_join_hash_free(&join_state.hash);
        free(raw_arena);
        free(raw_programs);
        free(lazy_storage);
        aigen_raw_tile_close(reader);
        return -1;
      }
      raw_candidate_rows += tile.rows;
      if (chain->filter_count > 0 && input_delta > tile.rows)
        filter_in[0] += input_delta - tile.rows;
    } else {
      lane_chain_apply_filters(lane, plan, chain, scan_spec, &tile,
                               sel_buffers, &rows, &sel, profiling, filter_in,
                               filter_out, filter_ns);
      if (lazy) {
        if (!lane_lazy_decode_sparse(&tile, columns, lazy_mask, sel, rows,
                                     lazy_buffers, error, capacity)) {
          lane_join_hash_free(&join_state.hash);
          free(raw_arena);
          free(raw_programs);
          free(lazy_storage);
          aigen_raw_tile_close(reader);
          return -1;
        }
        for (uint32_t column = 0; column < scan_spec->out_count; ++column)
          effective_data[column] =
              (lazy_mask & (1ull << column)) != 0
                  ? lazy_buffers[column]
                  : tile.data[column];
        effective.data = effective_data;
        lazy_rows += tile.rows;
      }
    }
    if (!raw_mode)
      total_rows += tile.rows;
    total_terminal_rows += rows;
    status = lane_chain_join_apply(lane, plan, scan_spec, terminal, &join_state,
                                   right, &effective, rows, sel, profiling,
                                   error, capacity);
    if (status <= 0) {
      lane_chain_join_release(&join_state, terminal, state, chain->terminal);
      free(raw_arena);
      free(raw_programs);
      free(lazy_storage);
      aigen_raw_tile_close(reader);
      return status < 0 ? -1 : 0;
    }
  }
  aigen_raw_table *kept = aigen_raw_tile_take_table(reader);
  aigen_raw_tile_close(reader);
  if (kept)
    state->raw[chain->scan] = kept;
  free(raw_arena);
  free(raw_programs);
  free(lazy_storage);
  if (profile) {
    lane_chain_fill_scan_filters(lane, profile, chain, total_rows, parse_ns,
                                 filter_in, filter_out, filter_ns);
    profile->node[chain->scan].lazy = lazy ? 1u : 0u;
    profile->node[chain->scan].lazy_columns = lazy ? lazy_columns : 0u;
    profile->node[chain->scan].lazy_rows = lazy_rows;
    profile->node[chain->scan].lazy_compact = compact_lazy ? 1u : 0u;
    profile->node[chain->scan].consumers = 1;
    profile->node[chain->scan].skipped_columns =
        lane_mask_count(dead_scan_mask);
    profile->node[chain->scan].raw_predicate =
        (raw_mode && !runtime_active) ? 1u : 0u;
    profile->node[chain->scan].scan_runtime_filter =
        runtime_active ? 1u : 0u;
    profile->node[chain->scan].raw_rows = raw_rows;
    profile->node[chain->scan].raw_candidates = raw_candidate_rows;
    profile->node[chain->scan].raw_eligible = raw_eligible ? 1u : 0u;
    profile->node[chain->scan].raw_columns = raw_predicate_columns;
    aigen_rel_node_profile *node_profile = &profile->node[chain->terminal];
    node_profile->node_index = chain->terminal;
    node_profile->kind = AIGEN_REL_NODE_JOIN;
    node_profile->input_rows = total_terminal_rows;
    node_profile->output_rows = join_state.output->rows;
    node_profile->build_rows = right->rows;
    node_profile->probe_rows = total_terminal_rows;
    node_profile->buckets = join_state.hash.capacity;
    node_profile->join_domain = join_state.hash.direct_mode ? 1u : 0u;
    node_profile->join_sorted_merge = join_state.merge_mode ? 1u : 0u;
    node_profile->join_host_probe = join_state.host_probe == 1 ? 1u : 0u;
    node_profile->mode = 1;
    node_profile->fused = 1;
    node_profile->elapsed_ns = join_state.elapsed_ns;
  }
  lane_join_hash_free(&join_state.hash);
  return 1;
}

static int lane_execute_normal(aigen_rel_lane *lane,
                               const aigen_rel_plan *plan,
                               aigen_rel_state *state, uint32_t node_index,
                               uint64_t live_mask,
                               aigen_rel_node_profile *profile, char *error,
                               size_t capacity) {
  const aigen_rel_node *node = &plan->node[node_index];
  struct timespec node_start, node_end;
  if (profile) {
    profile->node_index = node_index;
    profile->kind = (uint32_t)node->kind;
    if (node->kind == AIGEN_REL_NODE_SCAN)
      profile->consumers = lane_scan_consumer_count(plan, node_index);
    if (node->kind == AIGEN_REL_NODE_TOPN) {
      uint64_t input_rows = state->table[node->u.topn.input].rows;
      profile->input_rows = input_rows;
      profile->limit = node->u.topn.limit;
      profile->mode = (uint32_t)aigen_rel_policy_topn_mode(
          input_rows, node->u.topn.limit, node->u.topn.key_count);
    }
    clock_gettime(CLOCK_MONOTONIC_RAW, &node_start);
  }
  int ok = 0;
  switch (node->kind) {
  case AIGEN_REL_NODE_SCAN: {
    uint64_t dead_mask = lane_row_mask(node->out_count) & ~live_mask;
    if (profile)
      profile->skipped_columns = lane_mask_count(dead_mask);
    ok = aigen_rel_state_scan_skip(state, node_index, dead_mask, error,
                                   capacity);
    break;
  }
  case AIGEN_REL_NODE_FILTER:
    ok = lane_filter(lane, plan, state, node_index, profile, error, capacity);
    break;
  case AIGEN_REL_NODE_PROJECT:
    ok = lane_project(lane, plan, state, node_index, profile, error, capacity);
    break;
  case AIGEN_REL_NODE_JOIN:
    ok = lane_join(lane, plan, state, node_index, profile, error, capacity);
    break;
  case AIGEN_REL_NODE_GROUP:
    ok = lane_group(lane, plan, state, node_index, profile, error, capacity);
    break;
  case AIGEN_REL_NODE_TOPN: {
    aigen_rel_table *output = &state->table[node_index];
    ok = aigen_rel_apply_topn(node, &state->table[node->u.topn.input], output,
                              error, capacity);
    if (ok)
      state->table_owned[node_index] = 1;
    break;
  }
  }
  if (profile) {
    clock_gettime(CLOCK_MONOTONIC_RAW, &node_end);
    profile->elapsed_ns =
        (uint64_t)(node_end.tv_sec - node_start.tv_sec) * 1000000000ull +
        (uint64_t)(node_end.tv_nsec - node_start.tv_nsec);
    profile->output_rows = state->table[node_index].rows;
  }
  return ok;
}

static int lane_chain_fallback(aigen_rel_lane *lane,
                               const aigen_rel_plan *plan,
                               aigen_rel_state *state, const lane_chain *chain,
                               const uint64_t *live_masks,
                               aigen_rel_profile *profile, char *error,
                               size_t capacity) {
  int fused_first = 0;
  if (chain->filter_count > 0) {
    uint32_t first_filter = AIGEN_REL_INVALID;
    if (lane_scan_filter_target(plan, chain->scan, &first_filter) &&
        first_filter == chain->filters[0]) {
      int status = lane_scan_filter_execute(
          lane, plan, state, chain->scan, first_filter, chain->filters,
          chain->filter_count, live_masks[chain->scan],
          live_masks[first_filter], profile ? &profile->node[chain->scan] : NULL,
          profile ? &profile->node[first_filter] : NULL, error, capacity);
      if (status < 0)
        return 0;
      fused_first = status > 0;
    }
  }
  if (!fused_first &&
      !lane_execute_normal(lane, plan, state, chain->scan,
                           live_masks[chain->scan],
                           profile ? &profile->node[chain->scan] : NULL,
                           error, capacity))
    return 0;
  uint32_t start_filter = fused_first ? 1u : 0u;
  for (uint32_t index = start_filter; index < chain->filter_count; ++index) {
    uint32_t filter_node = chain->filters[index];
    if (!lane_execute_normal(lane, plan, state, filter_node,
                             live_masks[filter_node],
                             profile ? &profile->node[filter_node] : NULL,
                             error, capacity))
      return 0;
  }
  return lane_execute_normal(lane, plan, state, chain->terminal,
                             live_masks[chain->terminal],
                             profile ? &profile->node[chain->terminal] : NULL,
                             error, capacity);
}

typedef struct {
  lane_fanout_branch branch;
  lane_chain chain_view;
  lane_chain_group_state group;
  uint64_t sel_buffers[2][AIGEN_REL_SCAN_FILTER_TILE_ROWS];
  uint64_t filter_in[AIGEN_REL_MAX_NODES];
  uint64_t filter_out[AIGEN_REL_MAX_NODES];
  uint64_t filter_ns[AIGEN_REL_MAX_NODES];
  uint64_t total_terminal_rows;
  int prepared;
} lane_fanout_state;

static __attribute__((noinline)) void lane_fanout_cleanup(lane_fanout_state *states,
                                uint32_t branch_count,
                                const aigen_rel_plan *plan,
                                aigen_rel_state *state) {
  for (uint32_t index = 0; index < branch_count; ++index) {
    if (!states[index].prepared)
      continue;
    lane_chain_group_release(&states[index].group,
                             &plan->node[states[index].branch.terminal],
                             state, states[index].branch.terminal);
    states[index].prepared = 0;
  }
}

static int lane_fanout_fallback(aigen_rel_lane *lane,
                                const aigen_rel_plan *plan,
                                aigen_rel_state *state,
                                const lane_fanout *fanout,
                                const uint64_t *live_masks,
                                aigen_rel_profile *profile, char *error,
                                size_t capacity) {
  uint32_t nodes[AIGEN_REL_MAX_NODES];
  uint32_t count = 0;
  nodes[count++] = fanout->scan;
  for (uint32_t branch = 0; branch < fanout->branch_count; ++branch) {
    const lane_fanout_branch *item = &fanout->branches[branch];
    for (uint32_t filter = 0; filter < item->filter_count; ++filter) {
      uint32_t node_index = item->filters[filter];
      int seen = 0;
      for (uint32_t prior = 0; prior < count; ++prior)
        if (nodes[prior] == node_index)
          seen = 1;
      if (!seen && count < AIGEN_REL_MAX_NODES)
        nodes[count++] = node_index;
    }
    int seen = 0;
    for (uint32_t prior = 0; prior < count; ++prior)
      if (nodes[prior] == item->terminal)
        seen = 1;
    if (!seen && count < AIGEN_REL_MAX_NODES)
      nodes[count++] = item->terminal;
  }
  for (uint32_t index = 1; index < count; ++index) {
    uint32_t value = nodes[index];
    uint32_t cursor = index;
    while (cursor > 0 && nodes[cursor - 1] > value) {
      nodes[cursor] = nodes[cursor - 1];
      cursor--;
    }
    nodes[cursor] = value;
  }
  for (uint32_t index = 0; index < count; ++index) {
    uint32_t node_index = nodes[index];
    if (!lane_execute_normal(lane, plan, state, node_index,
                             live_masks[node_index],
                             profile ? &profile->node[node_index] : NULL,
                             error, capacity))
      return 0;
  }
  return 1;
}

static int lane_fanout_execute(aigen_rel_lane *lane,
                               const aigen_rel_plan *plan,
                               aigen_rel_state *state,
                               const lane_fanout *fanout,
                               uint64_t scan_live_mask,
                               aigen_rel_profile *profile, char *error,
                               size_t capacity) {
  const aigen_rel_node *scan_spec = &plan->node[fanout->scan];
  aigen_raw_column columns[AIGEN_REL_MAX_COLUMNS];
  if (!aigen_rel_build_raw_columns(scan_spec, columns)) {
    lane_error(error, capacity, "rel lane: invalid scan node");
    return -1;
  }
  uint64_t dead_scan_mask =
      lane_row_mask(scan_spec->out_count) & ~scan_live_mask;
  aigen_raw_tile_reader *reader = NULL;
  if (!aigen_raw_tile_open_provider(
          scan_spec->u.scan.path, columns, scan_spec->u.scan.column_count,
          scan_spec->u.scan.field_count, AIGEN_REL_SCAN_FILTER_TILE_ROWS,
          &lane->scan_pool->provider, &reader, error, capacity))
    return -1;
  if (dead_scan_mask &&
      !aigen_raw_tile_skip_columns(reader, dead_scan_mask, error, capacity)) {
    aigen_raw_tile_close(reader);
    return -1;
  }
  uint64_t row_bound = aigen_raw_tile_row_bound(reader);
  if (!aigen_rel_policy_scan_fanout_admit(fanout->branch_count, row_bound)) {
    aigen_raw_tile_close(reader);
    return 0;
  }
  int profiling = profile != NULL;
  uint64_t parse_ns = 0;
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
  uint64_t estimated_rows = row_bound;
  uint64_t consumed = aigen_raw_tile_consumed_bytes(reader);
  uint64_t total_bytes = aigen_raw_tile_bytes(reader);
  if (consumed > 0 && tile.rows > 0 && total_bytes > 0) {
    uint64_t scaled = total_bytes * tile.rows;
    estimated_rows = (scaled + consumed - 1u) / consumed;
    if (estimated_rows < tile.rows)
      estimated_rows = tile.rows;
    if (estimated_rows > row_bound)
      estimated_rows = row_bound;
  }
  lane_fanout_state states[AIGEN_REL_MAX_FANOUT_BRANCHES];
  memset(states, 0, sizeof(states));
  uint32_t branch_count = fanout->branch_count;
  for (uint32_t branch = 0; branch < branch_count; ++branch) {
    lane_fanout_state *branch_state = &states[branch];
    branch_state->branch = fanout->branches[branch];
    memcpy(branch_state->chain_view.filters, branch_state->branch.filters,
           sizeof(branch_state->chain_view.filters));
    branch_state->chain_view.scan = fanout->scan;
    branch_state->chain_view.filter_count =
        branch_state->branch.filter_count;
    branch_state->chain_view.terminal = branch_state->branch.terminal;
    uint64_t rows = 0;
    const uint64_t *sel = NULL;
    lane_chain_apply_filters(
        lane, plan, &branch_state->chain_view, scan_spec, &tile,
        branch_state->sel_buffers, &rows, &sel, profiling,
        branch_state->filter_in, branch_state->filter_out,
        branch_state->filter_ns);
    uint64_t estimated_terminal_rows = estimated_rows;
    if (tile.rows > 0) {
      uint64_t scaled = estimated_rows * rows;
      estimated_terminal_rows = (scaled + tile.rows - 1u) / tile.rows;
      if (estimated_terminal_rows < rows)
        estimated_terminal_rows = rows;
      if (estimated_terminal_rows > row_bound)
        estimated_terminal_rows = row_bound;
    }
    uint32_t terminal_index = branch_state->branch.terminal;
    const aigen_rel_node *terminal = &plan->node[terminal_index];
    if (lane_chain_group_prepare(
            lane, plan, state, scan_spec, terminal, terminal_index, &tile, rows,
            sel, row_bound, estimated_terminal_rows, profiling, 0,
            &branch_state->group, error, capacity) < 0) {
      lane_fanout_cleanup(states, branch_count, plan, state);
      aigen_raw_tile_close(reader);
      return -1;
    }
    branch_state->prepared = 1;
    int status = lane_chain_group_apply(
        lane, plan, scan_spec, terminal, &branch_state->group, &tile, rows, sel,
        profiling, error, capacity);
    if (status <= 0) {
      lane_fanout_cleanup(states, branch_count, plan, state);
      aigen_raw_tile_close(reader);
      return status < 0 ? -1 : 0;
    }
    branch_state->total_terminal_rows = rows;
  }
  uint64_t total_rows = tile.rows;
  for (;;) {
    parse_start = profiling ? lane_now_ns() : 0;
    got = aigen_raw_tile_next(reader, &tile, error, capacity);
    if (profiling)
      parse_ns += lane_now_ns() - parse_start;
    if (got < 0) {
      lane_fanout_cleanup(states, branch_count, plan, state);
      aigen_raw_tile_close(reader);
      return -1;
    }
    if (got == 0)
      break;
    for (uint32_t branch = 0; branch < branch_count; ++branch) {
      lane_fanout_state *branch_state = &states[branch];
      uint64_t rows = 0;
      const uint64_t *sel = NULL;
      lane_chain_apply_filters(
          lane, plan, &branch_state->chain_view, scan_spec, &tile,
          branch_state->sel_buffers, &rows, &sel, profiling,
          branch_state->filter_in, branch_state->filter_out,
          branch_state->filter_ns);
      uint32_t terminal_index = branch_state->branch.terminal;
      const aigen_rel_node *terminal = &plan->node[terminal_index];
      int status = lane_chain_group_apply(
          lane, plan, scan_spec, terminal, &branch_state->group, &tile,
          rows, sel, profiling, error, capacity);
      if (status <= 0) {
        lane_fanout_cleanup(states, branch_count, plan, state);
        aigen_raw_tile_close(reader);
        return status < 0 ? -1 : 0;
      }
      branch_state->total_terminal_rows += rows;
    }
    total_rows += tile.rows;
  }
  aigen_raw_table *kept = aigen_raw_tile_take_table(reader);
  aigen_raw_tile_close(reader);
  if (kept)
    state->raw[fanout->scan] = kept;
  for (uint32_t branch = 0; branch < branch_count; ++branch) {
    aigen_rel_buffer_free(states[branch].group.slots,
                          states[branch].group.slots_bytes,
                          states[branch].group.slots_mapped);
  }
  if (profile) {
    aigen_rel_node_profile *scan_profile = &profile->node[fanout->scan];
    scan_profile->node_index = fanout->scan;
    scan_profile->kind = AIGEN_REL_NODE_SCAN;
    scan_profile->input_rows = 0;
    scan_profile->output_rows = total_rows;
    scan_profile->mode = 3;
    scan_profile->fused = 1;
    scan_profile->consumers = branch_count;
    scan_profile->branches = branch_count;
    scan_profile->skipped_columns = lane_mask_count(dead_scan_mask);
    scan_profile->elapsed_ns = parse_ns;
    for (uint32_t branch = 0; branch < branch_count; ++branch) {
      lane_fanout_state *branch_state = &states[branch];
      for (uint32_t filter = 0; filter < branch_state->branch.filter_count;
           ++filter) {
        uint32_t filter_node = branch_state->branch.filters[filter];
        aigen_rel_node_profile *filter_profile = &profile->node[filter_node];
        filter_profile->node_index = filter_node;
        filter_profile->kind = AIGEN_REL_NODE_FILTER;
        filter_profile->input_rows = branch_state->filter_in[filter];
        filter_profile->output_rows = branch_state->filter_out[filter];
        filter_profile->mode = 3;
        filter_profile->selected_output = 0;
        filter_profile->fused = 1;
        filter_profile->elapsed_ns = branch_state->filter_ns[filter];
        const aigen_rel_host_filter *host_filter =
            (const aigen_rel_host_filter *)lane->host_filter[filter_node];
        filter_profile->filter_host_range =
            host_filter && host_filter->kind == AIGEN_REL_HOST_FILTER_RANGE
                ? 1u
                : 0u;
        filter_profile->filter_host_compare_simd =
            host_filter && aigen_rel_host_filter_vector_compare(host_filter)
                ? 1u
                : 0u;
      }
      uint32_t terminal_index = branch_state->branch.terminal;
      aigen_rel_node_profile *terminal_profile =
          &profile->node[terminal_index];
      terminal_profile->node_index = terminal_index;
      terminal_profile->kind = AIGEN_REL_NODE_GROUP;
      terminal_profile->input_rows = branch_state->total_terminal_rows;
      terminal_profile->output_rows = branch_state->group.groups;
      terminal_profile->buckets = branch_state->group.sorted
                                      ? 0
                                      : branch_state->group.hash_capacity;
      terminal_profile->mode = branch_state->group.sorted ? 1u : 0u;
      terminal_profile->group_host =
          branch_state->group.host_only ? 1u : 0u;
      terminal_profile->fused = 1;
      terminal_profile->elapsed_ns = branch_state->group.elapsed_ns;
    }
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
  uint64_t live_masks[AIGEN_REL_MAX_NODES];
  lane_compute_live_masks(plan, live_masks);
  uint8_t skip_node[AIGEN_REL_MAX_NODES] = {0};
  lane_chain chains[AIGEN_REL_MAX_NODES];
  lane_fanout fanouts[AIGEN_REL_MAX_NODES];
  for (uint32_t index = 0; index < AIGEN_REL_MAX_NODES; ++index) {
    memset(&chains[index], 0, sizeof(chains[index]));
    chains[index].terminal = AIGEN_REL_INVALID;
    memset(&fanouts[index], 0, sizeof(fanouts[index]));
  }
  for (uint32_t scan_node = 0; scan_node < plan->node_count; ++scan_node) {
    if (plan->node[scan_node].kind != AIGEN_REL_NODE_SCAN)
      continue;
    lane_fanout fanout;
    if (lane_detect_fanout(plan, scan_node, &fanout)) {
      if (fanouts[fanout.trigger].branch_count != 0)
        continue;
      fanouts[fanout.trigger] = fanout;
      skip_node[fanout.scan] = 1;
      for (uint32_t branch = 0; branch < fanout.branch_count; ++branch) {
        for (uint32_t filter = 0;
             filter < fanout.branches[branch].filter_count; ++filter)
          skip_node[fanout.branches[branch].filters[filter]] = 1;
        skip_node[fanout.branches[branch].terminal] = 1;
      }
      continue;
    }
    lane_chain chain;
    if (!lane_detect_chain(plan, scan_node, &chain))
      continue;
    if (chains[chain.terminal].terminal != AIGEN_REL_INVALID &&
        !lane_chain_prefer(plan, &chain, &chains[chain.terminal]))
      continue;
    chains[chain.terminal] = chain;
  }
  for (uint32_t terminal = 0; terminal < plan->node_count; ++terminal) {
    if (chains[terminal].terminal == AIGEN_REL_INVALID)
      continue;
    skip_node[chains[terminal].scan] = 1;
    for (uint32_t filter = 0; filter < chains[terminal].filter_count;
         ++filter)
      skip_node[chains[terminal].filters[filter]] = 1;
  }
  for (uint32_t node_index = 0; node_index < plan->node_count; ++node_index) {
    if (fanouts[node_index].branch_count != 0) {
      int status = lane_fanout_execute(
          lane, plan, state, &fanouts[node_index],
          live_masks[fanouts[node_index].scan], profile, error, capacity);
      if (status < 0) {
        aigen_rel_state_destroy(state);
        return 0;
      }
      if (status == 0 &&
          !lane_fanout_fallback(lane, plan, state, &fanouts[node_index],
                                live_masks, profile, error, capacity)) {
        aigen_rel_state_destroy(state);
        return 0;
      }
      continue;
    }
    if (skip_node[node_index])
      continue;
    if (chains[node_index].terminal != AIGEN_REL_INVALID) {
      const lane_chain *chain = &chains[node_index];
      int status = lane_chain_execute(lane, plan, state, chain,
                                      live_masks[chain->scan], profile, error,
                                      capacity);
      if (status < 0) {
        aigen_rel_state_destroy(state);
        return 0;
      }
      if (status == 0) {
        if (!lane_chain_fallback(lane, plan, state, chain, live_masks, profile,
                                 error, capacity)) {
          aigen_rel_state_destroy(state);
          return 0;
        }
      }
      continue;
    }
    const aigen_rel_node *node = &plan->node[node_index];
    aigen_rel_node_profile *node_profile =
        profile ? &profile->node[node_index] : NULL;
    struct timespec node_start, node_end;
    if (node_profile) {
      node_profile->node_index = node_index;
      node_profile->kind = (uint32_t)node->kind;
      if (node->kind == AIGEN_REL_NODE_SCAN)
        node_profile->consumers = lane_scan_consumer_count(plan, node_index);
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
      uint64_t dead_mask =
          lane_row_mask(node->out_count) & ~live_masks[node_index];
      if (node_profile)
        node_profile->skipped_columns = lane_mask_count(dead_mask);
      uint32_t filter_node = AIGEN_REL_INVALID;
      if (lane_scan_filter_target(plan, node_index, &filter_node)) {
        int status = lane_scan_filter_execute(
            lane, plan, state, node_index, filter_node, &filter_node, 1,
            live_masks[node_index], live_masks[filter_node], node_profile,
            profile ? &profile->node[filter_node] : NULL, error, capacity);
        if (status < 0) {
          ok = 0;
        } else if (status > 0) {
          ok = 1;
          fused_scan = 1;
          skip_node[filter_node] = 1;
        } else {
          ok = aigen_rel_state_scan_skip(state, node_index, dead_mask, error,
                                         capacity);
        }
      } else {
        ok = aigen_rel_state_scan_skip(state, node_index, dead_mask, error,
                                       capacity);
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
  int ok = lane_run_internal(lane, plan, result, profile, error, capacity);
  if (ok && profile) {
    for (uint32_t index = 0; index < profile->node_count; ++index) {
      if (profile->node[index].kind == AIGEN_REL_NODE_FILTER)
        profile->node[index].string_short_circuit =
            (uint32_t)aigen_rel_filter_short_circuit(
                plan, profile->node[index].node_index);
    }
  }
  return ok;
}
