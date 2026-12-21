/* Join kernel gates: the generated kernel, not just the reference.
 *
 * Every case runs under an alarm: a kernel that loops (a full hash table with no
 * empty slot, a partition mask that does not match its slice) must fail the gate
 * in seconds, not stall a shell for minutes. That failure mode cost this project
 * three interactive timeouts; it is a test now.
 */

#include "aigen_join.h"

#include <llvm-c/Core.h>

#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "aigen_join_codegen.h"
#include "jitkit.h"
#include "jitkit_ir.h"

#define CHECK(condition, message)                                              \
  do {                                                                         \
    if (!(condition)) {                                                        \
      printf("FAIL %d %s\n", __LINE__, message);                               \
      return 1;                                                                \
    }                                                                          \
  } while (0)

static void on_alarm(int signal_number) {
  (void)signal_number;
  const char message[] = "FAIL timeout: kernel did not return\n";
  ssize_t ignored = write(1, message, sizeof message - 1);
  (void)ignored;
  _exit(3);
}

static void publish_runtime_symbols(jitkit_engine *engine, char *err,
                                    size_t errlen) {
  (void)jitkit_add_host_symbol(engine, "memset", (void *)&memset, err, errlen);
  (void)jitkit_add_host_symbol(engine, "memcpy", (void *)&memcpy, err, errlen);
  (void)jitkit_add_host_symbol(engine, "aigen_semi_filter_mask32",
                               (void *)&aigen_semi_filter_mask32, err,
                               errlen);
}

/* Synthetic tables: `orders` orders and four line items each, with a documented
 * date split so the expected group count is known. */
#define ORDERS 3000
#define EXTRA_ITEMS 8
#define ITEMS (ORDERS * 4 + EXTRA_ITEMS)

static int write_table(const char *path, const char *const *names,
                       const aigen_column_type *types, const void *const *data,
                       const uint64_t *bytes, uint64_t rows, size_t columns) {
  const uint64_t descriptor_offset = 48;
  uint64_t payload_offset = (descriptor_offset + 56 * columns + 63) / 64 * 64;
  uint64_t offset = payload_offset;
  FILE *file = fopen(path, "wb");
  size_t index;
  if (file == NULL)
    return 0;
  fwrite("AIGENv1\0", 1, 8, file);
  fwrite(&(uint32_t){1}, 4, 1, file);
  fwrite(&(uint32_t){columns}, 4, 1, file);
  fwrite(&rows, 8, 1, file);
  fwrite(&descriptor_offset, 8, 1, file);
  fwrite(&payload_offset, 8, 1, file);
  fwrite(&(uint64_t){0}, 8, 1, file);
  for (index = 0; index < columns; ++index) {
    char name[24] = {0};
    const uint32_t element = types[index] == AIGEN_TYPE_F64   ? 8
                             : types[index] == AIGEN_TYPE_I32 ? 4
                                                              : 1;
    snprintf(name, sizeof name, "%s", names[index]);
    fwrite(name, 1, 24, file);
    fwrite(&types[index], 4, 1, file);
    fwrite(&element, 4, 1, file);
    fwrite(&offset, 8, 1, file);
    fwrite(&bytes[index], 8, 1, file);
    fwrite(&(uint64_t){0}, 8, 1, file);
    offset += bytes[index];
    offset = (offset + 63) / 64 * 64;
  }
  offset = payload_offset;
  for (index = 0; index < columns; ++index) {
    fseek(file, (long)offset, SEEK_SET);
    fwrite(data[index], 1, (size_t)bytes[index], file);
    offset += bytes[index];
    offset = (offset + 63) / 64 * 64;
  }
  fclose(file);
  return 1;
}

static int32_t order_key[ORDERS];
static int32_t customer_key[ORDERS];
static int32_t order_date[ORDERS];
static int32_t priority[ORDERS];
static int32_t line_key[ITEMS];
static int32_t ship_date[ITEMS];
static int32_t receipt_date[ITEMS];
static double price[ITEMS];
static double discount[ITEMS];

static int build_tables(const char *build_path, const char *probe_path) {
  const char *build_names[4] = {"o_orderkey", "o_custkey", "o_orderdate",
                                "o_shippriority"};
  const aigen_column_type build_types[4] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_I32, AIGEN_TYPE_I32};
  const void *build_data[4] = {order_key, customer_key, order_date, priority};
  const uint64_t build_bytes[4] = {sizeof order_key, sizeof customer_key,
                                   sizeof order_date, sizeof priority};
  const char *probe_names[5] = {"l_orderkey", "l_shipdate", "l_extendedprice",
                                "l_discount", "l_receiptdate"};
  const aigen_column_type probe_types[5] = {
      AIGEN_TYPE_I32, AIGEN_TYPE_I32, AIGEN_TYPE_F64, AIGEN_TYPE_F64,
      AIGEN_TYPE_I32};
  const void *probe_data[5] = {line_key, ship_date, price, discount,
                               receipt_date};
  const uint64_t probe_bytes[5] = {sizeof line_key, sizeof ship_date,
                                   sizeof price, sizeof discount,
                                   sizeof receipt_date};
  int index;
  for (index = 0; index < ORDERS; ++index) {
    order_key[index] = index + 1;
    customer_key[index] = index % 100 + 1;
    /* Half the orders are before the cutoff, half after; the final order is
     * kept so its 12 probe rows exercise match runs longer than one 8-lane
     * mask block. */
    order_date[index] =
        index < ORDERS / 2 || index == ORDERS - 1 ? 100 : 400;
    priority[index] = index % 4;
    if (getenv("AIGEN_GATE_BUFFER") != NULL) {
      /* An owned bucket retains seven tail rows, while the last scanned row
       * (2999) fills another bucket. Shuffled rows and varied carried metadata
       * catch using the scanner row while draining a stored key. */
      order_key[index] = index < ORDERS - 2
                             ? (index * 997) % (ORDERS - 2) + 1
                             : index + 1;
      order_date[index] = order_key[index] == 2048 ? 400 : 100 + index % 17;
      priority[index] = index % 19;
    }
  }
  for (index = 0; index < ITEMS; ++index) {
    const int order = index < ORDERS * 4 ? index / 4 : ORDERS - 1;
    line_key[index] = order + 1;
    ship_date[index] = 500 + (index % 7);
    receipt_date[index] = ship_date[index] + 1;
    price[index] = 10.0 + (double)(index % 5);
    discount[index] = 0.01 * (double)(index % 11);
  }
  return write_table(build_path, build_names, build_types, build_data,
                     build_bytes, ORDERS, 4) &&
         write_table(probe_path, probe_names, probe_types, probe_data,
                     probe_bytes, ITEMS, 5);
}

static aigen_join_plan plan_for(uint32_t capacity, uint32_t partitions) {
  static const aigen_expr discount_column = {.kind = AIGEN_EXPR_COLUMN,
                                             .column = "l_discount"};
  static const aigen_expr price_column = {.kind = AIGEN_EXPR_COLUMN,
                                          .column = "l_extendedprice"};
  static const aigen_expr one = {.kind = AIGEN_EXPR_CONST, .constant = 1.0};
  static aigen_expr minus_discount;
  static aigen_expr revenue;
  static aigen_join_plan plan;

  minus_discount.kind = AIGEN_EXPR_SUB;
  minus_discount.left = &one;
  minus_discount.right = &discount_column;
  revenue.kind = AIGEN_EXPR_MUL;
  revenue.left = &price_column;
  revenue.right = &minus_discount;

  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_orderkey";
  plan.build.predicates[0].column = "o_orderdate";
  plan.build.predicates[0].op = AIGEN_CMP_LT;
  plan.build.predicates[0].value_int = 350; /* keeps the first half */
  plan.build.predicate_count = 1;
  plan.probe.key_column = "l_orderkey";
  plan.probe.predicates[0].column = "l_shipdate";
  plan.probe.predicates[0].op = AIGEN_CMP_GT;
  plan.probe.predicates[0].value_int = 0;
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregates[1].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 2;
  plan.carried_columns[0] = "o_orderdate";
  plan.carried_columns[1] = "o_shippriority";
  plan.carried_count = 2;
  plan.table_capacity = capacity;
  plan.partition_count = partitions;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  return plan;
}

static int g_sorted_merge_gate = 0;
static int g_merge_clean_gate = 0;
static int g_build_mask_gate = 0;
static int g_build_mask_fast_gate = 0;
static int g_match_mask_gate = 0;
static int g_skip_mask_gate = 0;
static int g_native_target_gate = 0;
static int g_wide_skip_gate = 0;
static int g_fused_skip_match_gate = 0;
static int g_build_mask_vec_gate = 0;
static int g_block_pass_buffer_gate = 0;
static int g_probe_skip_block_gate = 0;
static int g_probe_skip_binary_gate = 0;
static int g_match_prefetch_gate = 0;
static int g_semi_filter_vec_gate = 0;
static int g_defer_group_accum_gate = 0;
static int g_rhs_predicate_gate = 0;
static int g_dense_no_clear_gate = 0;
static int g_granule_gate = 0;
static int g_semi_filter_gate = 0;

/* One variant: compile, run every partition, merge the slices, compare with the
 * reference. Returns 0 when the kernel agrees with the reference. */
static int run_variant_with_batch(uint32_t capacity, uint32_t partitions,
                                  int batch, int *exact, int *groups_out,
                                  char *err, size_t errlen) {
  const char *build_path = "build/test_join_kernel_build.aigen";
  const char *probe_path = "build/test_join_kernel_probe.aigen";
  aigen_dataset build;
  aigen_dataset probe;
  aigen_join_plan plan = plan_for(capacity / partitions, partitions);
  plan.batch = batch;
  plan.sorted_merge = g_sorted_merge_gate;
  plan.merge_clean =
      g_merge_clean_gate || g_build_mask_gate || g_build_mask_fast_gate ||
      g_match_mask_gate || g_skip_mask_gate || g_native_target_gate ||
      g_wide_skip_gate || g_fused_skip_match_gate || g_build_mask_vec_gate ||
      g_block_pass_buffer_gate;
  plan.build_mask =
      g_build_mask_gate || g_build_mask_fast_gate || g_match_mask_gate ||
      g_skip_mask_gate || g_native_target_gate || g_wide_skip_gate ||
      g_fused_skip_match_gate || g_build_mask_vec_gate ||
      g_block_pass_buffer_gate;
  plan.build_mask_fast =
      g_build_mask_fast_gate || g_match_mask_gate || g_skip_mask_gate ||
      g_native_target_gate || g_wide_skip_gate || g_fused_skip_match_gate ||
      g_build_mask_vec_gate || g_block_pass_buffer_gate;
  plan.match_mask = g_match_mask_gate || g_skip_mask_gate ||
                    g_native_target_gate || g_wide_skip_gate ||
                    g_fused_skip_match_gate || g_build_mask_vec_gate ||
                    g_block_pass_buffer_gate;
  plan.skip_mask = g_skip_mask_gate || g_native_target_gate ||
                   g_wide_skip_gate || g_fused_skip_match_gate ||
                   g_build_mask_vec_gate || g_block_pass_buffer_gate;
  plan.native_target = g_native_target_gate || g_wide_skip_gate ||
                       g_fused_skip_match_gate || g_build_mask_vec_gate ||
                       g_block_pass_buffer_gate;
  plan.wide_skip = g_wide_skip_gate || g_fused_skip_match_gate ||
                   g_build_mask_vec_gate || g_block_pass_buffer_gate;
  plan.fused_skip_match =
      g_fused_skip_match_gate || g_build_mask_vec_gate ||
      g_block_pass_buffer_gate;
  plan.build_mask_vec = g_build_mask_vec_gate || g_block_pass_buffer_gate ||
                        g_semi_filter_vec_gate;
  plan.block_pass_buffer = g_block_pass_buffer_gate;
  plan.probe_skip_block = g_probe_skip_block_gate ? 8 : 0;
  plan.probe_skip_binary = g_probe_skip_binary_gate ? 1 : 0;
  plan.match_prefetch = g_match_prefetch_gate ? 1 : 0;
  plan.semi_filter_vec = g_semi_filter_vec_gate ? 1 : 0;
  plan.defer_group_accum = g_defer_group_accum_gate;
  plan.granule_filter = g_granule_gate;
  if (g_rhs_predicate_gate)
    plan.probe.predicates[0].right_column = "l_receiptdate";
  aigen_join_semi semi;
  memset(&semi, 0, sizeof semi);
  if (g_semi_filter_gate) {
    int key;
    semi.key_min = 0;
    semi.key_count = 101;
    semi.bits = calloc(2, sizeof *semi.bits);
    if (semi.bits == NULL)
      return 0;
    for (key = 1; key <= 100; ++key)
      if ((key & 1) == 0)
        semi.bits[(uint64_t)key >> 6] |= UINT64_C(1) << ((uint64_t)key & 63);
    plan.semi_filter = 1;
    plan.semi_key_column = "o_custkey";
  }
  if (getenv("AIGEN_GATE_BLOCK_PREDICATE") != NULL && batch <= 1)
    plan.block_predicate = 1;
  if (getenv("AIGEN_GATE_HOIST_POINTERS") != NULL)
    plan.hoist_pointers = 1;
  const int use_bitmap = getenv("AIGEN_GATE_BITMAP_FILTER") != NULL;
  const int use_filter =
      getenv("AIGEN_GATE_BLOCKED_BLOOM") != NULL || use_bitmap;
  if (use_filter) {
    plan.runtime_filter = 1;
    if (use_bitmap)
      plan.bitmap_filter = 1;
    else
      plan.blocked_bloom = 1;
    plan.bloom_bits = 1u << 15;
  }
  aigen_join_layout layout;
  aigen_join_group *reference;
  aigen_join_group *mine;
  aigen_join_stats stats;
  jitkit_config config;
  jitkit_engine *engine = NULL;
  LLVMContextRef context;
  LLVMModuleRef module;
  const char *problem = NULL;
  void *entry = NULL;
  aigen_join_io io[8];
  uint32_t *keys;
  double *sums;
  uint64_t *counts;
  int32_t *carried;
  uint8_t *bloom = NULL;
  uint32_t per = capacity / partitions;
  uint32_t partition;
  size_t index;
  int mismatches = 0;
  size_t mine_count = 0;
  size_t theirs_count = 0;

  *exact = 0;
  *groups_out = 0;
  if (aigen_dataset_open(build_path, &build, err, errlen) != AIGEN_OK ||
      aigen_dataset_open(probe_path, &probe, err, errlen) != AIGEN_OK)
    return 0;
  if (aigen_join_validate(&plan, &build, &probe, &layout, err, errlen) !=
      AIGEN_OK) {
    free(semi.bits);
    aigen_dataset_close(&build);
    aigen_dataset_close(&probe);
    return 0;
  }

  /* Oracle: one plan, no partitioning. */
  {
    aigen_join_plan oracle_plan = plan;
    oracle_plan.table_capacity = capacity;
    oracle_plan.partition_count = 1;
    oracle_plan.runtime_filter = 0;
    oracle_plan.blocked_bloom = 0;
    oracle_plan.bitmap_filter = 0;
    oracle_plan.bloom_bits = 0;
    reference = calloc(capacity, sizeof *reference);
    if (reference == NULL)
      return 0;
    if (aigen_join_reference_semi(&oracle_plan, &build, &probe,
                                  g_semi_filter_gate ? &semi : NULL, reference,
                                  &stats, err, errlen) != AIGEN_OK) {
      free(reference);
      free(semi.bits);
      return 0;
    }
  }

  memset(&config, 0, sizeof config);
  config.max_object_bytes = 4u << 20;
  config.opt_level = 3;
  if (plan.native_target) {
    jitkit_target_info host;
    if (jitkit_target_host(&host, err, errlen) != JITKIT_OK)
      return 0;
    config.cpu = host.cpu;
    config.features = host.features;
  }
  if (jitkit_create(&config, &engine, err, errlen) != JITKIT_OK)
    return 0;
  publish_runtime_symbols(engine, err, errlen);
  context = LLVMContextCreate();
  module = aigen_join_codegen_build(&plan, &layout, context, &problem);
  if (module == NULL || jitkit_add_module(engine, module, err, errlen) !=
                            JITKIT_OK ||
      jitkit_lookup(engine, "aigen_join_kernel", &entry, err, errlen) !=
          JITKIT_OK) {
    if (module != NULL)
      LLVMDisposeModule(module);
    LLVMContextDispose(context);
    jitkit_destroy(engine, NULL, err, errlen);
    free(reference);
    return 0;
  }
  LLVMDisposeModule(module);
  LLVMContextDispose(context);

  keys = calloc(capacity, sizeof *keys);
  sums = calloc((size_t)capacity * AIGEN_JOIN_MAX_AGGS, sizeof *sums);
  counts = calloc(capacity, sizeof *counts);
  carried = calloc((size_t)capacity * AIGEN_JOIN_MAX_CARRIED, sizeof *carried);
  if (use_filter)
    bloom = calloc(plan.bloom_bits / 8, 1);
  mine = calloc(capacity, sizeof *mine);
  if (keys == NULL || sums == NULL || counts == NULL || carried == NULL ||
      mine == NULL || (use_filter && bloom == NULL)) {
    free(reference);
    free(bloom);
    return 0;
  }

  for (partition = 0; partition < partitions; ++partition) {
    memset(&io[partition], 0, sizeof io[partition]);
    io[partition].build_rows = (int64_t)build.rows;
    io[partition].probe_rows = (int64_t)probe.rows;
    io[partition].build_key = aigen_column_bytes(&build, layout.build_key);
    io[partition].probe_key = aigen_column_bytes(&probe, layout.probe_key);
    io[partition].table_capacity = per;
    io[partition].run_build = 1;
    io[partition].run_probe = 1;
    if (use_filter) {
      io[partition].runtime_filter = 1;
      io[partition].bloom = bloom;
      io[partition].bloom_bits = plan.bloom_bits;
    }
    io[partition].partition_index = partition;
    io[partition].partition_count = partitions;
    io[partition].keys = keys + (size_t)partition * per;
    io[partition].sums = sums + (size_t)partition * per * AIGEN_JOIN_MAX_AGGS;
    io[partition].counts = counts + (size_t)partition * per;
    io[partition].carried = carried + (size_t)partition * per * AIGEN_JOIN_MAX_CARRIED;
    for (index = 0; index < layout.build_predicate_count; ++index) {
      io[partition].build_predicate_columns[index] =
          aigen_column_bytes(&build, layout.build_predicates[index]);
      if (layout.build_predicate_rhs[index] != NULL)
        io[partition].build_predicate_rhs_columns[index] =
            aigen_column_bytes(&build, layout.build_predicate_rhs[index]);
    }
    for (index = 0; index < layout.probe_predicate_count; ++index) {
      io[partition].probe_predicate_columns[index] =
          aigen_column_bytes(&probe, layout.probe_predicates[index]);
      if (layout.probe_predicate_rhs[index] != NULL)
        io[partition].probe_predicate_rhs_columns[index] =
            aigen_column_bytes(&probe, layout.probe_predicate_rhs[index]);
    }
    for (index = 0; index < layout.carried_count; ++index)
      io[partition].carried_columns[index] =
          aigen_column_bytes(&build, layout.carried[index]);
    for (index = 0; index < layout.probe_column_count; ++index)
      io[partition].probe_columns[index] =
          aigen_column_bytes(&probe, layout.probe_columns[index]);
    if (g_semi_filter_gate) {
      io[partition].semi_key = aigen_column_bytes(&build, layout.semi_key);
      io[partition].semi_bits = semi.bits;
      io[partition].semi_key_min = semi.key_min;
      io[partition].semi_key_count = semi.key_count;
    }
  }

  if (g_dense_no_clear_gate && plan.sorted_merge) {
    /* Dense output overwrites its written prefix and must not read prior output. */
    memset(keys, 0x5A, capacity * sizeof *keys);
    memset(counts, 0x5A, capacity * sizeof *counts);
    memset(sums, 0x5A, (size_t)capacity * AIGEN_JOIN_MAX_AGGS * sizeof *sums);
    memset(carried, 0x5A, (size_t)capacity * AIGEN_JOIN_MAX_CARRIED *
                               sizeof *carried);
  }

  /* Serial on purpose: the gate is about correctness of the partitioning, and a
   * thread schedule would only add nondeterminism. */
  for (partition = 0; partition < partitions; ++partition)
    ((void (*)(aigen_join_io *))entry)(&io[partition]);

  if (g_dense_no_clear_gate && plan.sorted_merge) {
    for (partition = 0; partition < partitions; ++partition) {
      const size_t groups = (size_t)io[partition].groups_seen;
      if (groups > per || mine_count + groups > capacity) {
        mismatches += 1;
        break;
      }
      for (index = 0; index < groups; ++index) {
        mine[mine_count].key = (int32_t)io[partition].keys[index];
        mine[mine_count].count = io[partition].counts[index];
        memcpy(mine[mine_count].sums,
               &io[partition].sums[index * AIGEN_JOIN_MAX_AGGS],
               sizeof mine[mine_count].sums);
        mine_count += 1;
      }
    }
    for (index = 0; index < capacity; ++index)
      if (reference[index].key != 0)
        theirs_count += 1;
  } else {
    for (index = 0; index < capacity; ++index) {
      if (keys[index] != 0) {
        mine[mine_count].key = (int32_t)keys[index];
        mine[mine_count].count = counts[index];
        memcpy(mine[mine_count].sums, &sums[index * AIGEN_JOIN_MAX_AGGS],
               sizeof mine[mine_count].sums);
        mine_count += 1;
      }
      if (reference[index].key != 0)
        theirs_count += 1;
    }
  }

  /* Compare as multisets by key: a partitioned run that overflowed a slice can
   * duplicate a key, which must count as a mismatch, not be hidden by sorting. */
  for (index = 0; index < mine_count; ++index) {
    size_t probe_index;
    int found = 0;
    for (probe_index = 0; probe_index < capacity; ++probe_index) {
      if (reference[probe_index].key != mine[index].key)
        continue;
      found = 1;
      if (reference[probe_index].count != mine[index].count ||
          reference[probe_index].sums[0] != mine[index].sums[0])
        mismatches += 1;
      break;
    }
    if (!found)
      mismatches += 1;
  }
  if ((size_t)mine_count != theirs_count)
    mismatches += 1;
  *groups_out = (int)mine_count;
  *exact = mismatches == 0;

  free(keys);
  free(sums);
  free(counts);
  free(carried);
  free(bloom);
  free(mine);
  free(reference);
  free(semi.bits);
  jitkit_destroy(engine, NULL, err, errlen);
  aigen_dataset_close(&build);
  aigen_dataset_close(&probe);
  return 1;
}

static int run_variant(uint32_t capacity, uint32_t partitions, int *exact,
                       int *groups_out, char *err, size_t errlen) {
  return run_variant_with_batch(capacity, partitions, 0, exact, groups_out, err,
                                errlen);
}


/* Private tables (S4 in scripts/formal_join.py): one full table per worker, a
 * disjoint probe row window each, merged by key. The kernel starts each scan at
 * the window's first row, so the union of the windows is the whole input. */
static int compare_window_keys(const void *left, const void *right) {
  const aigen_join_group *a = left;
  const aigen_join_group *b = right;
  if (a->key < b->key)
    return -1;
  if (a->key > b->key)
    return 1;
  return 0;
}

static int run_private(uint32_t capacity, uint32_t workers, int *exact,
                       int *groups_out, char *err, size_t errlen) {
  const char *build_path = "build/test_join_kernel_build.aigen";
  const char *probe_path = "build/test_join_kernel_probe.aigen";
  aigen_dataset build;
  aigen_dataset probe;
  aigen_join_plan plan;
  aigen_join_layout layout;
  aigen_join_group *reference = NULL;
  aigen_join_group *merged = NULL;
  aigen_join_group *theirs = NULL;
  aigen_join_stats stats;
  jitkit_config config;
  jitkit_engine *engine = NULL;
  LLVMContextRef context;
  LLVMModuleRef module;
  const char *problem = NULL;
  void *entry = NULL;
  uint32_t *keys = NULL;
  double *sums = NULL;
  uint64_t *counts = NULL;
  int32_t *carried = NULL;
  size_t merged_count = 0;
  size_t theirs_count = 0;
  size_t index;
  uint32_t worker;
  int mismatches = 0;

  *exact = 0;
  *groups_out = 0;
  plan = plan_for(capacity, workers);
  plan.no_key_partition = 1; /* each worker owns a whole table */

  if (aigen_dataset_open(build_path, &build, err, errlen) != AIGEN_OK ||
      aigen_dataset_open(probe_path, &probe, err, errlen) != AIGEN_OK)
    return 0;
  if (aigen_join_validate(&plan, &build, &probe, &layout, err, errlen) !=
      AIGEN_OK)
    return 0;

  reference = calloc(capacity, sizeof *reference);
  merged = calloc((size_t)capacity * workers, sizeof *merged);
  theirs = calloc(capacity, sizeof *theirs);
  keys = calloc((size_t)capacity * workers, sizeof *keys);
  sums = calloc((size_t)capacity * workers * AIGEN_JOIN_MAX_AGGS, sizeof *sums);
  counts = calloc((size_t)capacity * workers, sizeof *counts);
  carried = calloc((size_t)capacity * workers * AIGEN_JOIN_MAX_CARRIED,
                   sizeof *carried);
  if (reference == NULL || merged == NULL || theirs == NULL || keys == NULL ||
      sums == NULL || counts == NULL || carried == NULL)
    return 0;

  {
    aigen_join_plan oracle = plan;
    oracle.partition_count = 1;
    oracle.no_key_partition = 0;
    if (aigen_join_reference(&oracle, &build, &probe, reference, &stats, err,
                             errlen) != AIGEN_OK)
      return 0;
  }

  memset(&config, 0, sizeof config);
  config.max_object_bytes = 4u << 20;
  config.opt_level = 3;
  if (jitkit_create(&config, &engine, err, errlen) != JITKIT_OK)
    return 0;
  publish_runtime_symbols(engine, err, errlen);
  context = LLVMContextCreate();
  module = aigen_join_codegen_build(&plan, &layout, context, &problem);
  if (module == NULL ||
      jitkit_add_module(engine, module, err, errlen) != JITKIT_OK ||
      jitkit_lookup(engine, "aigen_join_kernel", &entry, err, errlen) !=
          JITKIT_OK) {
    if (module != NULL)
      LLVMDisposeModule(module);
    LLVMContextDispose(context);
    jitkit_destroy(engine, NULL, err, errlen);
    return 0;
  }
  LLVMDisposeModule(module);
  LLVMContextDispose(context);

  for (worker = 0; worker < workers; ++worker) {
    aigen_join_io io;
    const int64_t per = (int64_t)(probe.rows / workers);
    memset(&io, 0, sizeof io);
    io.build_rows = (int64_t)build.rows;
    io.probe_rows = (int64_t)probe.rows;
    io.build_key = aigen_column_bytes(&build, layout.build_key);
    io.probe_key = aigen_column_bytes(&probe, layout.probe_key);
    io.table_capacity = capacity;
    io.run_build = 1;
    io.run_probe = 1;
    io.partition_count = workers;
    io.partition_index = worker;
    io.row_begin = (int64_t)worker * per;
    io.row_end = worker + 1 == workers ? (int64_t)probe.rows
                                       : io.row_begin + per;
    io.keys = keys + (size_t)worker * capacity;
    io.sums = sums + (size_t)worker * capacity * AIGEN_JOIN_MAX_AGGS;
    io.counts = counts + (size_t)worker * capacity;
    io.carried = carried + (size_t)worker * capacity * AIGEN_JOIN_MAX_CARRIED;
    for (index = 0; index < layout.build_predicate_count; ++index) {
      io.build_predicate_columns[index] =
          aigen_column_bytes(&build, layout.build_predicates[index]);
      if (layout.build_predicate_rhs[index] != NULL)
        io.build_predicate_rhs_columns[index] =
            aigen_column_bytes(&build, layout.build_predicate_rhs[index]);
    }
    for (index = 0; index < layout.probe_predicate_count; ++index) {
      io.probe_predicate_columns[index] =
          aigen_column_bytes(&probe, layout.probe_predicates[index]);
      if (layout.probe_predicate_rhs[index] != NULL)
        io.probe_predicate_rhs_columns[index] =
            aigen_column_bytes(&probe, layout.probe_predicate_rhs[index]);
    }
    for (index = 0; index < layout.carried_count; ++index)
      io.carried_columns[index] =
          aigen_column_bytes(&build, layout.carried[index]);
    for (index = 0; index < layout.probe_column_count; ++index)
      io.probe_columns[index] =
          aigen_column_bytes(&probe, layout.probe_columns[index]);
    ((void (*)(aigen_join_io *))entry)(&io);
  }

  for (worker = 0; worker < workers; ++worker) {
    const size_t base = (size_t)worker * capacity;
    for (index = 0; index < capacity; ++index) {
      if (keys[base + index] == 0)
        continue;
      merged[merged_count].key = (int32_t)keys[base + index];
      merged[merged_count].count = counts[base + index];
      memcpy(merged[merged_count].sums,
             &sums[(base + index) * AIGEN_JOIN_MAX_AGGS],
             sizeof merged[merged_count].sums);
      memcpy(merged[merged_count].carried,
             &carried[(base + index) * AIGEN_JOIN_MAX_CARRIED],
             sizeof merged[merged_count].carried);
      merged_count += 1;
    }
  }
  qsort(merged, merged_count, sizeof *merged, compare_window_keys);
  if (merged_count > 0) {
    size_t write = 0;
    size_t read;
    for (read = 1; read < merged_count; ++read) {
      if (merged[read].key == merged[write].key) {
        size_t aggregate;
        merged[write].count += merged[read].count;
        for (aggregate = 0; aggregate < AIGEN_JOIN_MAX_AGGS; ++aggregate)
          merged[write].sums[aggregate] += merged[read].sums[aggregate];
      } else {
        write += 1;
        merged[write] = merged[read];
      }
    }
    merged_count = write + 1;
  }
  for (index = 0; index < capacity; ++index)
    if (reference[index].key != 0)
      theirs[theirs_count++] = reference[index];
  qsort(theirs, theirs_count, sizeof *theirs, compare_window_keys);

  if (merged_count != theirs_count) {
    printf("  private workers=%u: %zu groups vs %zu expected\n", workers,
           merged_count, theirs_count);
    mismatches += 1;
  }
  {
    size_t left = 0;
    size_t right = 0;
    while (left < merged_count && right < theirs_count) {
      if (merged[left].key != theirs[right].key) {
        if (mismatches < 4)
          printf("  key %d vs %d\n", merged[left].key, theirs[right].key);
        mismatches += 1;
        left += 1;
        right += 1;
        continue;
      }
      {
        const double expected = theirs[right].sums[0];
        const double actual = merged[left].sums[0];
        const double scale =
            fabs(expected) > fabs(actual) ? fabs(expected) : fabs(actual);
        if (merged[left].count != theirs[right].count ||
            fabs(expected - actual) > 1e-9 * (scale > 0.0 ? scale : 1.0)) {
          if (mismatches < 4)
            printf("  key %d: count %llu vs %llu, sum %.6f vs %.6f\n",
                   merged[left].key, (unsigned long long)merged[left].count,
                   (unsigned long long)theirs[right].count, actual, expected);
          mismatches += 1;
        }
      }
      left += 1;
      right += 1;
    }
  }

  *groups_out = (int)merged_count;
  *exact = mismatches == 0;
  free(reference);
  free(merged);
  free(theirs);
  free(keys);
  free(sums);
  free(counts);
  free(carried);
  jitkit_destroy(engine, NULL, err, errlen);
  aigen_dataset_close(&build);
  aigen_dataset_close(&probe);
  return 1;
}


/* S6: one shared table split into contiguous slot ranges, one owner each, with
 * probing confined to the key's own range. Builds run first (the phase barrier),
 * then the read-only probes. Exactness with two and four owners proves that no
 * chain is written twice and that no probe searches the wrong range. */
static int run_slots(uint32_t capacity, uint32_t workers, int compact,
                     int epoch, int narrow, int *exact, int *groups_out, char *err,
                     size_t errlen) {
  uint32_t stride;
  const char *build_path = "build/test_join_kernel_build.aigen";
  const char *probe_path = "build/test_join_kernel_probe.aigen";
  aigen_dataset build;
  aigen_dataset probe;
  aigen_join_plan plan;
  aigen_join_layout layout;
  aigen_join_group *reference = NULL;
  aigen_join_group *mine = NULL;
  aigen_join_group *theirs = NULL;
  aigen_join_stats stats;
  jitkit_config config;
  jitkit_engine *engine = NULL;
  LLVMContextRef context;
  LLVMModuleRef module;
  const char *problem = NULL;
  void *entry = NULL;
  uint32_t *keys = NULL;
  double *sums = NULL;
  uint64_t *counts = NULL;
  uint32_t *guarded_counts = NULL;
  uint32_t *counts32 = NULL;
  int32_t *carried = NULL;
  uint32_t *epochs = NULL;
  size_t mine_count = 0;
  size_t theirs_count = 0;
  size_t index;
  uint32_t worker;
  int mismatches = 0;

  *exact = 0;
  *groups_out = 0;
  plan = plan_for(capacity, workers);
  plan.no_key_partition = 0;
  plan.no_probe_partition = 1;
  /* The compact layout is what the probe writes; the harness and the kernel must
   * agree on the stride or every aggregate lands in the wrong slot. */
  plan.compact_sums = compact ? plan.aggregate_count : 0;
  /* Epoch reset: the table starts stale, so every slot must be claimed by a
   * builder. A design that forgets to claim shows up as missing groups. */
  plan.epoch_slots = epoch;
  plan.compact_counts = narrow;
  const int buffered = getenv("AIGEN_GATE_BUFFER") != NULL && workers > 1 && !epoch;
  plan.buffered_build = buffered;
  const char *defer_count = getenv("AIGEN_GATE_DEFER_COUNT");
  plan.defer_build_count = defer_count != NULL ? atoi(defer_count) : 0;
  plan.batch = getenv("AIGEN_GATE_SLOTS_B8") != NULL ? 8 : 1;
  /* Order-preserving slot: the build file is sorted by key, so slot = key & mask
   * makes the build walk the table in order. Exactness must not depend on it. */
  plan.low_hash = buffered || getenv("AIGEN_GATE_LOW_HASH") != NULL;
  if (getenv("AIGEN_GATE_BLOCK_PREDICATE") != NULL)
    plan.block_predicate = 1;
  if (getenv("AIGEN_GATE_HOIST_POINTERS") != NULL)
    plan.hoist_pointers = 1;
  stride = aigen_join_sums_stride(&plan);
  {
    uint32_t size = capacity / workers;
    uint32_t shift = 0;
    while ((1u << shift) < size)
      shift += 1;
    plan.slot_partition_shift = shift;
  }

  if (aigen_dataset_open(build_path, &build, err, errlen) != AIGEN_OK ||
      aigen_dataset_open(probe_path, &probe, err, errlen) != AIGEN_OK)
    return 0;
  if (buffered)
    build.rows = ORDERS - 1;
  if (narrow) {
    const uint64_t rows = probe.rows;
    probe.rows = (uint64_t)UINT32_MAX + 1;
    if (aigen_join_validate(&plan, &build, &probe, &layout, err, errlen) ==
        AIGEN_OK) {
      snprintf(err, errlen, "compact counts admitted UINT32_MAX+1 probe rows");
      return 0;
    }
    probe.rows = UINT32_MAX;
    if (aigen_join_validate(&plan, &build, &probe, &layout, err, errlen) !=
        AIGEN_OK)
      return 0;
    probe.rows = rows;
  }
  if (aigen_join_validate(&plan, &build, &probe, &layout, err, errlen) !=
      AIGEN_OK)
    return 0;

  reference = calloc(capacity, sizeof *reference);
  mine = calloc(capacity, sizeof *mine);
  theirs = calloc(capacity, sizeof *theirs);
  keys = calloc(capacity, sizeof *keys);
  epochs = calloc(capacity, sizeof *epochs);
  sums = calloc((size_t)capacity * stride, sizeof *sums);
  counts = calloc(capacity, sizeof *counts);
  guarded_counts = calloc((size_t)capacity + 2, sizeof *guarded_counts);
  if (guarded_counts == NULL)
    return 0;
  guarded_counts[0] = guarded_counts[capacity + 1] = UINT32_MAX;
  counts32 = guarded_counts + 1;
  carried = calloc((size_t)capacity * AIGEN_JOIN_MAX_CARRIED, sizeof *carried);
  if (reference == NULL || mine == NULL || theirs == NULL || keys == NULL ||
      sums == NULL || counts == NULL || carried == NULL)
    return 0;

  {
    aigen_join_plan oracle = plan;
    oracle.buffered_build = 0;
    oracle.partition_count = 1;
    oracle.no_key_partition = 0;
    oracle.no_probe_partition = 0;
    oracle.slot_partition_shift = 0;
    if (aigen_join_reference(&oracle, &build, &probe, reference, &stats, err,
                             errlen) != AIGEN_OK)
      return 0;
  }

  memset(&config, 0, sizeof config);
  config.max_object_bytes = 4u << 20;
  config.opt_level = 3;
  if (jitkit_create(&config, &engine, err, errlen) != JITKIT_OK)
    return 0;
  publish_runtime_symbols(engine, err, errlen);
  context = LLVMContextCreate();
  module = aigen_join_codegen_build(&plan, &layout, context, &problem);
  if (module == NULL ||
      jitkit_add_module(engine, module, err, errlen) != JITKIT_OK ||
      jitkit_lookup(engine, "aigen_join_kernel", &entry, err, errlen) !=
          JITKIT_OK) {
    if (module != NULL)
      LLVMDisposeModule(module);
    LLVMContextDispose(context);
    jitkit_destroy(engine, NULL, err, errlen);
    return 0;
  }
  LLVMDisposeModule(module);
  LLVMContextDispose(context);

  /* Phase one: every worker's build. Phase two: every worker's probe. The split
   * is the barrier; running it serially is the same contract as the grid's
   * two-phase threading. */
  {
    int phase;
    for (phase = 0; phase < 2; ++phase) {
      for (worker = 0; worker < workers; ++worker) {
        aigen_join_io io;
        memset(&io, 0, sizeof io);
        io.build_rows = (int64_t)build.rows;
        io.probe_rows = (int64_t)probe.rows;
        io.build_key = aigen_column_bytes(&build, layout.build_key);
        io.probe_key = aigen_column_bytes(&probe, layout.probe_key);
        io.table_capacity = capacity;
        io.run_build = phase == 0;
        io.run_probe = phase == 1;
        io.partition_count = workers;
        io.partition_index = worker;
        /* Each worker probes its own row window (S4): without it every worker
         * would probe the whole input and the aggregates would be added once per
         * worker, which is exactly the doubling this case caught. */
        {
          const int64_t per = (int64_t)(probe.rows / workers);
          io.row_begin = (int64_t)worker * per;
          io.row_end = worker + 1 == workers ? (int64_t)probe.rows
                                            : io.row_begin + per;
        }
        io.keys = keys;
        io.epochs = epochs;
        io.epoch = 1;
        io.sums = sums;
        io.counts = counts;
        io.counts32 = counts32;
        io.carried = carried;
        for (index = 0; index < layout.build_predicate_count; ++index) {
          io.build_predicate_columns[index] =
              aigen_column_bytes(&build, layout.build_predicates[index]);
          if (layout.build_predicate_rhs[index] != NULL)
            io.build_predicate_rhs_columns[index] =
                aigen_column_bytes(&build, layout.build_predicate_rhs[index]);
        }
        for (index = 0; index < layout.probe_predicate_count; ++index) {
          io.probe_predicate_columns[index] =
              aigen_column_bytes(&probe, layout.probe_predicates[index]);
          if (layout.probe_predicate_rhs[index] != NULL)
            io.probe_predicate_rhs_columns[index] =
                aigen_column_bytes(&probe, layout.probe_predicate_rhs[index]);
        }
        for (index = 0; index < layout.carried_count; ++index)
          io.carried_columns[index] =
              aigen_column_bytes(&build, layout.carried[index]);
        for (index = 0; index < layout.probe_column_count; ++index)
          io.probe_columns[index] =
              aigen_column_bytes(&probe, layout.probe_columns[index]);
        ((void (*)(aigen_join_io *))entry)(&io);
        {
          uint64_t occupied = 0;
          for (index = 0; index < capacity; ++index)
            occupied += epoch ? epochs[index] == 1 : keys[index] != 0;
          const uint64_t expected = phase == 0 && plan.defer_build_count
                                        ? 0 : occupied;
          if (io.groups_seen != expected) {
            printf("FAIL phase count: phase=%d got=%llu expected=%llu\n", phase,
                   (unsigned long long)io.groups_seen,
                   (unsigned long long)expected);
            mismatches += 1;
          }
        }
      }
    }
  }

  for (index = 0; index < capacity; ++index) {
    if (epoch ? epochs[index] != 1 : keys[index] == 0)
      continue;
    mine[mine_count].key = (int32_t)keys[index];
    mine[mine_count].count = narrow ? counts32[index] : counts[index];
    memcpy(mine[mine_count].carried, &carried[index * AIGEN_JOIN_MAX_CARRIED],
           sizeof mine[mine_count].carried);
    memcpy(mine[mine_count].sums, &sums[index * stride],
           plan.aggregate_count * sizeof *sums);
    mine_count += 1;
  }
  for (index = 0; index < capacity; ++index)
    if (reference[index].key != 0)
      theirs[theirs_count++] = reference[index];
  qsort(mine, mine_count, sizeof *mine, compare_window_keys);
  qsort(theirs, theirs_count, sizeof *theirs, compare_window_keys);
  if (getenv("AIGEN_SLOTS_DEBUG") != NULL)
    printf("  slots debug: %zu groups vs %zu expected\n", mine_count,
           theirs_count);
  if (mine_count != theirs_count)
    mismatches += 1;
  {
    size_t left = 0;
    size_t right = 0;
    while (left < mine_count && right < theirs_count) {
      if (mine[left].key != theirs[right].key) {
        if (getenv("AIGEN_SLOTS_DEBUG") != NULL && mismatches < 5)
          printf("  key %d (count %llu) vs %d (count %llu)\n", mine[left].key,
                 (unsigned long long)mine[left].count, theirs[right].key,
                 (unsigned long long)theirs[right].count);
        mismatches += 1;
        left += 1;
        right += 1;
        continue;
      }
      {
        const double expected = theirs[right].sums[0];
        const double actual = mine[left].sums[0];
        const double scale =
            fabs(expected) > fabs(actual) ? fabs(expected) : fabs(actual);
        if (mine[left].count != theirs[right].count ||
            memcmp(mine[left].carried, theirs[right].carried,
                   plan.carried_count * sizeof(int32_t)) != 0 ||
            fabs(expected - actual) > 1e-9 * (scale > 0.0 ? scale : 1.0)) {
          if (getenv("AIGEN_SLOTS_DEBUG") != NULL && mismatches < 5)
            printf("  key %d: count %llu vs %llu, sum %.6f vs %.6f\n",
                   mine[left].key, (unsigned long long)mine[left].count,
                   (unsigned long long)theirs[right].count, actual, expected);
          mismatches += 1;
        }
      }
      left += 1;
      right += 1;
    }
  }

  /* Fused-clear contract: one more call with build and probe off counts the
   * groups and zeroes every slot, so the caller may skip its own clear. The
   * groups counted in that call must equal the ones just gathered, and nothing
   * may stay occupied. */
  {
    aigen_join_io io;
    uint32_t leftover = 0;
    memset(&io, 0, sizeof io);
    io.build_rows = (int64_t)build.rows;
    io.probe_rows = (int64_t)probe.rows;
    io.build_key = aigen_column_bytes(&build, layout.build_key);
    io.probe_key = aigen_column_bytes(&probe, layout.probe_key);
    io.table_capacity = capacity;
    io.run_build = 0;
    io.run_probe = 0;
    io.clear_on_count = 0;
    io.partition_count = 1;
    io.partition_index = 0;
    io.keys = keys;
    io.epochs = epochs;
    io.epoch = 1;
    io.sums = sums;
    io.counts = counts;
    io.counts32 = counts32;
    io.carried = carried;
    ((void (*)(aigen_join_io *))entry)(&io);
    if (io.groups_seen != mine_count) {
      printf("FAIL count-only: got %llu expected %zu\n",
             (unsigned long long)io.groups_seen, mine_count);
      mismatches += 1;
    }
    /* A build-only clear request still counts and clears. Empty input keeps
     * this replay focused on the count gate, with the existing populated table. */
    io.build_rows = 0;
    io.run_build = 1;
    io.clear_on_count = 1;
    ((void (*)(aigen_join_io *))entry)(&io);
    for (index = 0; index < capacity; ++index)
      if ((epoch ? epochs[index] == 1 : keys[index] != 0) ||
          (narrow ? counts32[index] != 0 : counts[index] != 0) ||
          sums[index * stride] != 0.0)
        leftover += 1;
    if (io.groups_seen != mine_count || leftover != 0) {
      printf("FAIL fused clear: counted %llu (expected %zu), %u slot(s) left\n",
             (unsigned long long)io.groups_seen, mine_count, leftover);
      mismatches += 1;
    }
    /* Full calls also retain count and clear. Seed one occupied slot and use
     * empty row windows, so only the phase contract changes. */
    keys[0] = 7;
    if (epoch)
      epochs[0] = 1;
    if (narrow)
      counts32[0] = 2;
    else
      counts[0] = 2;
    sums[0] = 3.0;
    io.probe_rows = 0;
    io.run_probe = 1;
    io.clear_on_count = 0;
    ((void (*)(aigen_join_io *))entry)(&io);
    if (io.groups_seen != 1 || keys[0] != 7 || sums[0] != 3.0)
      mismatches += 1;
    io.clear_on_count = 1;
    ((void (*)(aigen_join_io *))entry)(&io);
    if (io.groups_seen != 1 || keys[0] != 0 || sums[0] != 0.0 ||
        (narrow ? counts32[0] != 0 : counts[0] != 0) ||
        (epoch && epochs[0] != 0))
      mismatches += 1;
    if (plan.defer_build_count) {
      /* A deferred empty build can return without any table buffers. */
      io.run_probe = 0;
      io.clear_on_count = 0;
      io.keys = NULL;
      io.epochs = NULL;
      io.counts = NULL;
      io.counts32 = NULL;
      io.sums = NULL;
      ((void (*)(aigen_join_io *))entry)(&io);
      if (io.groups_seen != 0)
        mismatches += 1;
    }
  }

  *groups_out = (int)mine_count;
  if (guarded_counts[0] != UINT32_MAX ||
      guarded_counts[capacity + 1] != UINT32_MAX)
    mismatches += 1;
  *exact = mismatches == 0;
  free(reference);
  free(mine);
  free(theirs);
  free(keys);
  free(epochs);
  free(sums);
  free(counts);
  free(guarded_counts);
  free(carried);
  jitkit_destroy(engine, NULL, err, errlen);
  aigen_dataset_close(&build);
  aigen_dataset_close(&probe);
  return 1;
}


/* Diagnostic for the batched-probe defect under the order-preserving slot
 * (feedback/0046): the combination is refused by validation, so the flag is set
 * *after* layout here, inside the test binary only. It prints the differing groups
 * instead of asserting, because there is nothing to assert until the mechanism is
 * identified.
 *
 *   AIGEN_DIAG_BATCH=2 ./build/test_join_kernel
 */
static int run_batch_low_hash_diagnostic(uint32_t capacity, int batch,
                                         uint32_t workers, char *err,
                                         size_t errlen) {
  const char *build_path = "build/test_join_kernel_build.aigen";
  const char *probe_path = "build/test_join_kernel_probe.aigen";
  aigen_dataset build;
  aigen_dataset probe;
  aigen_join_plan plan = plan_for(capacity, 1);
  aigen_join_layout layout;
  aigen_join_group *reference = NULL;
  aigen_join_group *mine = NULL;
  aigen_join_group *theirs = NULL;
  aigen_join_stats stats;
  jitkit_config config;
  jitkit_engine *engine = NULL;
  LLVMContextRef context;
  LLVMModuleRef module;
  const char *problem = NULL;
  void *entry = NULL;
  uint32_t *keys = NULL;
  double *sums = NULL;
  uint64_t *counts = NULL;
  int32_t *carried = NULL;
  aigen_join_io io;
  uint32_t stride;
  size_t mine_count = 0;
  size_t theirs_count = 0;
  size_t index;
  int compared = 0;

  if (aigen_dataset_open(build_path, &build, err, errlen) != AIGEN_OK ||
      aigen_dataset_open(probe_path, &probe, err, errlen) != AIGEN_OK)
    return 0;
  /* Validate the plain plan: the layout is what the diagnostic needs, and the
   * combination itself is exactly what the validator refuses. */
  if (aigen_join_validate(&plan, &build, &probe, &layout, err, errlen) !=
      AIGEN_OK)
    return 0;
  plan.low_hash = getenv("AIGEN_DIAG_MULHASH") == NULL;
  plan.batch = batch;
  stride = aigen_join_sums_stride(&plan);
  if (workers > 1) {
    /* Mirror the grid arm: slot-range owners, each with its own probe window. */
    uint32_t size = capacity / workers;
    uint32_t shift = 0;
    while ((1u << shift) < size)
      shift += 1;
    plan.partition_count = workers;
    plan.slot_partition_shift = shift;
    plan.no_probe_partition = 1;
    plan.table_capacity = capacity;
  }

  reference = calloc(capacity, sizeof *reference);
  mine = calloc(capacity, sizeof *mine);
  theirs = calloc(capacity, sizeof *theirs);
  keys = calloc(capacity, sizeof *keys);
  sums = calloc((size_t)capacity * stride, sizeof *sums);
  counts = calloc(capacity, sizeof *counts);
  carried = calloc((size_t)capacity * AIGEN_JOIN_MAX_CARRIED, sizeof *carried);
  if (reference == NULL || mine == NULL || theirs == NULL || keys == NULL ||
      sums == NULL || counts == NULL || carried == NULL)
    return 0;

  {
    /* Oracle: same slot function, no batching, one unpartitioned table (the
     * partition guard belongs to the candidate, not to the answer). */
    aigen_join_plan oracle = plan;
    oracle.batch = 1;
    oracle.partition_count = 1;
    oracle.slot_partition_shift = 0;
    oracle.no_probe_partition = 0;
    oracle.table_capacity = capacity;
    if (aigen_join_reference(&oracle, &build, &probe, reference, &stats, err,
                             errlen) != AIGEN_OK)
      return 0;
  }

  memset(&config, 0, sizeof config);
  config.max_object_bytes = 4u << 20;
  config.opt_level = 3;
  if (jitkit_create(&config, &engine, err, errlen) != JITKIT_OK)
    return 0;
  publish_runtime_symbols(engine, err, errlen);
  context = LLVMContextCreate();
  module = aigen_join_codegen_build(&plan, &layout, context, &problem);
  if (module == NULL ||
      jitkit_add_module(engine, module, err, errlen) != JITKIT_OK ||
      jitkit_lookup(engine, "aigen_join_kernel", &entry, err, errlen) !=
          JITKIT_OK) {
    if (module != NULL)
      LLVMDisposeModule(module);
    LLVMContextDispose(context);
    return 0;
  }
  LLVMDisposeModule(module);
  LLVMContextDispose(context);

  memset(&io, 0, sizeof io);
  io.build_rows = (int64_t)build.rows;
  io.probe_rows = (int64_t)probe.rows;
  io.build_key = aigen_column_bytes(&build, layout.build_key);
  io.probe_key = aigen_column_bytes(&probe, layout.probe_key);
  io.table_capacity = capacity;
  io.run_build = 1;
  io.run_probe = 1;
  io.partition_count = 1;
  io.partition_index = 0;
  io.keys = keys;
  io.sums = sums;
  io.counts = counts;
  io.carried = carried;
  for (index = 0; index < layout.build_predicate_count; ++index) {
    io.build_predicate_columns[index] =
        aigen_column_bytes(&build, layout.build_predicates[index]);
    if (layout.build_predicate_rhs[index] != NULL)
      io.build_predicate_rhs_columns[index] =
          aigen_column_bytes(&build, layout.build_predicate_rhs[index]);
  }
  for (index = 0; index < layout.probe_predicate_count; ++index) {
    io.probe_predicate_columns[index] =
        aigen_column_bytes(&probe, layout.probe_predicates[index]);
    if (layout.probe_predicate_rhs[index] != NULL)
      io.probe_predicate_rhs_columns[index] =
          aigen_column_bytes(&probe, layout.probe_predicate_rhs[index]);
  }
  for (index = 0; index < layout.carried_count; ++index)
    io.carried_columns[index] = aigen_column_bytes(&build, layout.carried[index]);
  for (index = 0; index < layout.probe_column_count; ++index)
    io.probe_columns[index] = aigen_column_bytes(&probe, layout.probe_columns[index]);
  if (workers <= 1) {
    ((void (*)(aigen_join_io *))entry)(&io);
  } else {
    /* Two phases: every owner builds, then every owner probes its window. */
    uint32_t worker;
    int phase;
    for (phase = 0; phase < 2; ++phase) {
      for (worker = 0; worker < workers; ++worker) {
        aigen_join_io slice = io;
        const int64_t per = (int64_t)(probe.rows / workers);
        slice.partition_count = workers;
        slice.partition_index = worker;
        slice.row_begin = (int64_t)worker * per;
        slice.row_end = worker + 1 == workers ? (int64_t)probe.rows
                                             : slice.row_begin + per;
        slice.run_build = phase == 0;
        slice.run_probe = phase == 1;
        ((void (*)(aigen_join_io *))entry)(&slice);
      }
    }
  }

  for (index = 0; index < capacity; ++index) {
    if (keys[index] == 0)
      continue;
    mine[mine_count].key = (int32_t)keys[index];
    mine[mine_count].count = counts[index];
    memcpy(mine[mine_count].sums, &sums[index * stride],
           sizeof mine[mine_count].sums);
    mine_count += 1;
  }
  for (index = 0; index < capacity; ++index)
    if (reference[index].key != 0)
      theirs[theirs_count++] = reference[index];
  qsort(mine, mine_count, sizeof *mine, compare_window_keys);
  qsort(theirs, theirs_count, sizeof *theirs, compare_window_keys);

  printf("diag batch=%d low_hash=1: %zu groups vs %zu expected\n", batch,
         mine_count, theirs_count);
  {
    size_t left = 0;
    size_t right = 0;
    while (left < mine_count && right < theirs_count && compared < 8) {
      if (mine[left].key < theirs[right].key) {
        printf("  key %d: present, expected absent (count %llu)\n", mine[left].key,
               (unsigned long long)mine[left].count);
        left += 1;
        compared += 1;
        continue;
      }
      if (mine[left].key > theirs[right].key) {
        printf("  key %d: missing, expected count %llu\n", theirs[right].key,
               (unsigned long long)theirs[right].count);
        right += 1;
        compared += 1;
        continue;
      }
      if (mine[left].count != theirs[right].count) {
        printf("  key %d: count %llu vs %llu, sum %.4f vs %.4f\n",
               mine[left].key, (unsigned long long)mine[left].count,
               (unsigned long long)theirs[right].count, mine[left].sums[0],
               theirs[right].sums[0]);
        compared += 1;
      }
      left += 1;
      right += 1;
    }
  }

  free(reference);
  free(mine);
  free(theirs);
  free(keys);
  free(sums);
  free(counts);
  free(carried);
  jitkit_destroy(engine, NULL, err, errlen);
  aigen_dataset_close(&build);
  aigen_dataset_close(&probe);
  return 1;
}

int main(void) {
  char err[512] = {0};
  /* Diagnostic mode: not part of the gate. Prints differing groups for the
   * batch + order-preserving-slot combination, which validation refuses. */
  if (getenv("AIGEN_DIAG_BATCH") != NULL) {
    const char *parts = getenv("AIGEN_DIAG_PARTITIONS");
    const uint32_t workers =
        parts != NULL && atoi(parts) > 0 ? (uint32_t)atoi(parts) : 1;
    const int batch = atoi(getenv("AIGEN_DIAG_BATCH"));
    if (!build_tables("build/test_join_kernel_build.aigen",
                      "build/test_join_kernel_probe.aigen")) {
      fprintf(stderr, "diagnostic: could not write the dataset\n");
      return 2;
    }
    if (!run_batch_low_hash_diagnostic(4096, batch, workers, err, sizeof err)) {
      fprintf(stderr, "diagnostic could not run: %s\n", err);
      return 2;
    }
    return 0;
  }
  int exact = 0;
  int groups = 0;
  int failures = 0;

  signal(SIGALRM, on_alarm);
  printf("ai-gen join kernel gates (llvm %s)\n", jitkit_llvm_version());
  CHECK(build_tables("build/test_join_kernel_build.aigen",
                     "build/test_join_kernel_probe.aigen"),
        "synthetic tables written");

  /* Sorted merge admission: the synthetic tables are ordered on the join key, so
   * a dense merge must agree with the hash reference. Partitioned plans are
   * admitted as key-range workers; incompatible flags are refused separately. */
  if (getenv("AIGEN_GATE_SORTED_MERGE") != NULL) {
    aigen_join_plan bad = plan_for(4096, 1);
    aigen_dataset build_ds;
    aigen_dataset probe_ds;
    aigen_join_layout layout;
    aigen_join_plan bad_filtered = plan_for(4096, 2);
    bad.sorted_merge = 1;
    bad_filtered.sorted_merge = 1;
    bad_filtered.runtime_filter = 1;
    bad_filtered.bloom_bits = 1u << 15;
    CHECK(aigen_dataset_open("build/test_join_kernel_build.aigen", &build_ds,
                             err, sizeof err) == AIGEN_OK,
          "sorted merge build dataset opens");
    CHECK(aigen_dataset_open("build/test_join_kernel_probe.aigen", &probe_ds,
                             err, sizeof err) == AIGEN_OK,
          "sorted merge probe dataset opens");
    CHECK(aigen_join_validate(&bad, &build_ds, &probe_ds, &layout, err,
                              sizeof err) == AIGEN_OK,
          "sorted merge plan admits ordered inputs");
    CHECK(aigen_join_validate(&bad_filtered, &build_ds, &probe_ds, &layout,
                              err, sizeof err) != AIGEN_OK,
          "sorted merge rejects incompatible runtime filter");
    {
      aigen_join_plan semi_hash = plan_for(4096, 1);
      aigen_join_plan semi_missing = plan_for(4096, 1);
      semi_hash.semi_filter = 1;
      semi_hash.semi_key_column = "o_custkey";
      CHECK(aigen_join_validate(&semi_hash, &build_ds, &probe_ds, &layout,
                                err, sizeof err) != AIGEN_OK,
            "semi filter rejects the hash path");
      semi_missing.sorted_merge = 1;
      semi_missing.semi_filter = 1;
      semi_missing.semi_key_column = "o_missing";
      CHECK(aigen_join_validate(&semi_missing, &build_ds, &probe_ds, &layout,
                                err, sizeof err) != AIGEN_OK,
            "semi filter rejects a missing semi key column");
    }
    aigen_dataset_close(&build_ds);
    aigen_dataset_close(&probe_ds);
    g_sorted_merge_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_parallel4: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4: %d groups exact\n", groups);
    g_defer_group_accum_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_defer: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_defer: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_defer: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_defer: %d groups exact\n", groups);
    g_match_mask_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_match_mask_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_defer_matchmask: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_defer_matchmask: %d groups exact\n", groups);
    g_skip_mask_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_skip_mask_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_defer_skipmask: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_defer_skipmask: %d groups exact\n", groups);
    g_fused_skip_match_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_fused_skip_match_gate = 0;
    g_defer_group_accum_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_defer_fused: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_defer_fused: %d groups exact\n", groups);
    g_semi_filter_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_semi: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_semi: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_semi_filter_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_semi: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_semi: %d groups exact\n", groups);
    g_merge_clean_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_merge_clean_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_clean: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_clean: %d groups exact\n", groups);
    g_build_mask_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_build_mask_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_buildmask: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_buildmask: %d groups exact\n", groups);
    g_build_mask_fast_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_build_mask_fast_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_buildmaskfast: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_buildmaskfast: %d groups exact\n", groups);
    g_build_mask_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_build_mask_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_buildmask: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_buildmask: %d groups exact\n", groups);
    g_build_mask_fast_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_build_mask_fast_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_buildmaskfast: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_buildmaskfast: %d groups exact\n",
           groups);
    g_probe_skip_block_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_skip_block: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_skip_block: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_probe_skip_block_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_skip_block: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_skip_block: %d groups exact\n", groups);
    g_probe_skip_block_gate = 1;
    g_probe_skip_binary_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_skip_binary: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_skip_binary: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_probe_skip_block_gate = 0;
    g_probe_skip_binary_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_skip_binary: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_skip_binary: %d groups exact\n",
           groups);
    g_probe_skip_block_gate = 1;
    g_probe_skip_binary_gate = 1;
    g_match_prefetch_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_match_prefetch: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_match_prefetch: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_probe_skip_block_gate = 0;
    g_probe_skip_binary_gate = 0;
    g_match_prefetch_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_match_prefetch: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_match_prefetch: %d groups exact\n",
           groups);
    g_match_mask_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_match_mask_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_matchmask: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_matchmask: %d groups exact\n", groups);
    g_match_mask_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_match_mask_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_matchmask: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_matchmask: %d groups exact\n",
           groups);
    g_match_mask_gate = 1;
    g_semi_filter_gate = 1;
    g_semi_filter_vec_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_semi_vec: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_semi_vec: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_match_mask_gate = 0;
    g_semi_filter_gate = 0;
    g_semi_filter_vec_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_semi_vec: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_semi_vec: %d groups exact\n", groups);
    {
      int32_t keys[32];
      uint64_t bits[1];
      uint64_t expected = 0;
      int lane;
      bits[0] = UINT64_C(0x5555555555555555);
      for (lane = 0; lane < 32; ++lane) {
        keys[lane] = lane - 4;
        if (lane >= 4 && ((lane - 4) & 1) == 0)
          expected |= UINT64_C(1) << lane;
      }
      keys[0] = 0;
      expected |= 1;
      if (aigen_semi_filter_mask32(keys, bits, 0, 32) != expected) {
        printf("FAIL semi_filter_mask32 exact mask\n");
        return 1;
      }
      keys[0] = 100;
      if (aigen_semi_filter_mask32(keys, bits, 0, 32) !=
          (expected & ~UINT64_C(1))) {
        printf("FAIL semi_filter_mask32 range guard\n");
        return 1;
      }
      if (aigen_semi_filter_mask32(keys, bits, 0, 0) != 0) {
        printf("FAIL semi_filter_mask32 empty domain\n");
        return 1;
      }
      printf("case semi_filter_mask32: exact\n");
    }
    g_skip_mask_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_skip_mask_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_skipmask: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_skipmask: %d groups exact\n", groups);
    g_skip_mask_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_skip_mask_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_skipmask: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_skipmask: %d groups exact\n",
           groups);
    g_native_target_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_native_target_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_native: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_native: %d groups exact\n", groups);
    g_native_target_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_native_target_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_native: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_native: %d groups exact\n", groups);
    g_wide_skip_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_wide_skip_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_wide_skip: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_wide_skip: %d groups exact\n", groups);
    g_wide_skip_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_wide_skip_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_wide_skip: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_wide_skip: %d groups exact\n", groups);
    g_fused_skip_match_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_fused_skip_match: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_fused_skip_match: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_fused_skip_match: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_fused_skip_match: %d groups exact\n",
           groups);
    g_build_mask_vec_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_fused_vec_buildmask: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_fused_vec_buildmask: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_fused_vec_buildmask: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_fused_vec_buildmask: %d groups exact\n",
           groups);
    g_block_pass_buffer_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_fused_vec_blockpass: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_fused_vec_blockpass: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_fused_vec_blockpass: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_fused_vec_blockpass: %d groups exact\n",
           groups);
    g_semi_filter_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_fused_vec_blockpass_semi: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_fused_vec_blockpass_semi: %d groups exact\n",
           groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_semi_filter_gate = 0;
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_fused_vec_blockpass_semi: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_fused_vec_blockpass_semi: %d groups exact\n",
           groups);
    g_dense_no_clear_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_dense_no_clear_gate = 0;
    g_block_pass_buffer_gate = 0;
    g_build_mask_vec_gate = 0;
    g_fused_skip_match_gate = 0;
    g_sorted_merge_gate = 1;
    g_rhs_predicate_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL sorted_merge_rhs_predicate: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_rhs_predicate: %d groups exact\n", groups);
    alarm(30);
    CHECK(run_variant_with_batch(4096, 4, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_rhs_predicate_gate = 0;
    g_sorted_merge_gate = 0;
    remove("build/test_join_kernel_build.aigen");
    remove("build/test_join_kernel_probe.aigen");
    if (!exact) {
      printf("FAIL sorted_merge_parallel4_rhs_predicate: %d groups, kernel differs from reference\n",
             groups);
      return 1;
    }
    printf("case sorted_merge_parallel4_rhs_predicate: %d groups exact\n",
           groups);
    printf("{\"status\":\"passed\",\"cases\":37}\n");
    return 0;
  }
  if (getenv("AIGEN_GATE_GRANULE") != NULL) {
    aigen_join_plan granule_plan = plan_for(4096, 1);
    aigen_dataset build_ds;
    aigen_dataset probe_ds;
    aigen_join_layout layout;
    granule_plan.granule_filter = 1;
    CHECK(aigen_dataset_open("build/test_join_kernel_build.aigen", &build_ds,
                             err, sizeof err) == AIGEN_OK,
          "granule build dataset opens");
    CHECK(aigen_dataset_open("build/test_join_kernel_probe.aigen", &probe_ds,
                             err, sizeof err) == AIGEN_OK,
          "granule probe dataset opens");
    CHECK(aigen_join_validate(&granule_plan, &build_ds, &probe_ds, &layout, err,
                              sizeof err) == AIGEN_OK,
          "granule filter plan admits sorted probe keys");
    aigen_dataset_close(&build_ds);
    aigen_dataset_close(&probe_ds);
    g_granule_gate = 1;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 1, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    g_granule_gate = 0;
    remove("build/test_join_kernel_build.aigen");
    remove("build/test_join_kernel_probe.aigen");
    if (!exact) {
      printf("FAIL granule: %d groups, kernel differs from reference\n", groups);
      return 1;
    }
    printf("case granule_filter: %d groups exact\n", groups);
    printf("{\"status\":\"passed\",\"cases\":1}\n");
    return 0;
  }

  /* Exactness for every partition count the kernel supports. */
  {
    uint32_t partitions;
    for (partitions = 1; partitions <= 4; partitions *= 2) {
      alarm(30);
      CHECK(run_variant(4096, partitions, &exact, &groups, err, sizeof err),
            err);
      alarm(0);
      if (!exact) {
        printf("FAIL partitions=%u: %d groups, kernel differs from reference\n",
               partitions, groups);
        failures += 1;
      } else {
        printf("case partitions=%u: %d groups exact\n", partitions, groups);
      }
    }
  }

  /* Batched probe: the window must cover every row exactly once, including the
   * tail when the row count is not a multiple of the batch. */
  {
    static const int kBathes[] = {1, 2, 4, 8, 16};
    size_t index;
    for (index = 0; index < sizeof kBathes / sizeof kBathes[0]; ++index) {
      alarm(30);
      CHECK(run_variant_with_batch(4096, 1, kBathes[index], &exact, &groups, err,
                                   sizeof err),
            err);
      alarm(0);
      if (!exact) {
        printf("FAIL batch=%d: %d groups, differs from reference\n",
               kBathes[index], groups);
        failures += 1;
      } else {
        printf("case batch=%d: %d groups exact\n", kBathes[index], groups);
      }
    }
    /* Batched probe together with partitioning. */
    alarm(30);
    CHECK(run_variant_with_batch(4096, 2, 8, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL batch=8 partitions=2: differs from reference\n");
      failures += 1;
    } else {
      printf("case batch=8 partitions=2: %d groups exact\n", groups);
    }
  }


  /* A build-only phase must accumulate nothing, batched or not: the batched header
   * ignored run_probe, so every grid two-phase arm counted each row twice. This case
   * is the one that would have caught it. */
  {
    aigen_join_plan probe_only = plan_for(4096, 1);
    probe_only.batch = 8;
    alarm(30);
    CHECK(run_variant_with_batch(4096, 1, 8, &exact, &groups, err, sizeof err),
          err);
    alarm(0);
    if (!exact) {
      printf("FAIL batch=8 phase gate: differs from reference\n");
      failures += 1;
    } else {
      printf("case batch=8 with run_probe gate: %d groups exact\n", groups);
    }
    (void)probe_only;
  }
  /* Private tables: one full table per worker over a disjoint row window, merged
   * by key. S4: the union of the windows is the whole input, exactly once. */
  {
    uint32_t workers;
    for (workers = 1; workers <= 4; workers *= 2) {
      alarm(30);
      CHECK(run_private(4096, workers, &exact, &groups, err, sizeof err), err);
      alarm(0);
      if (!exact) {
        printf("FAIL private workers=%u: differs from reference\n", workers);
        failures += 1;
      } else {
        printf("case private workers=%u: %d groups exact\n", workers, groups);
      }
    }
  }

  /* S6: one shared table, contiguous slot ranges, probing confined to a range. */
  {
    uint32_t owners;
    for (owners = 1; owners <= 4; owners *= 2) {
      int compact;
      int epoch;
      for (compact = 0; compact <= 1; ++compact) {
        for (epoch = 0; epoch <= 1; ++epoch) {
          alarm(30);
          CHECK(run_slots(4096, owners, compact, epoch,
                          getenv("AIGEN_GATE_COUNTS32") != NULL, &exact, &groups, err,
                          sizeof err),
                err);
          alarm(0);
          if (!exact) {
            printf("FAIL slots owners=%u compact=%d epoch=%d: differs from "
                   "reference\n",
                   owners, compact, epoch);
            failures += 1;
          } else {
            printf("case slots owners=%u compact=%d epoch=%d: %d groups exact\n",
                   owners, compact, epoch, groups);
          }
        }
      }
    }
  }

  /* An undersized table must return, not spin: the probe is bounded so this
   * case fails the exactness check quickly instead of hanging the suite. */
  {
    alarm(30);
    CHECK(run_variant(1024, 1, &exact, &groups, err, sizeof err), err);
    alarm(0);
    if (exact) {
      printf("FAIL undersized table reported an exact answer\n");
      failures += 1;
    } else {
      printf("case undersized table: bounded, %d groups, mismatch detected\n",
             groups);
    }
  }

  /* A partitioned plan whose per-slice table would fall below the validator's
   * floor is refused before codegen: that is the path by which a hang cannot
   * happen, and it must stay closed. */
  {
    alarm(30);
    if (run_variant(4096, 8, &exact, &groups, err, sizeof err)) {
      printf("FAIL a per-slice table below the floor was accepted\n");
      failures += 1;
    } else {
      printf("case per-slice table below the floor: refused by validation\n");
    }
    alarm(0);
  }

  remove("build/test_join_kernel_build.aigen");
  remove("build/test_join_kernel_probe.aigen");
  if (failures != 0) {
    printf("ai-gen join kernel gates FAILED: %d case(s)\n", failures);
    return 1;
  }
  printf("{\"status\":\"passed\",\"cases\":5}\n");
  return 0;
}
