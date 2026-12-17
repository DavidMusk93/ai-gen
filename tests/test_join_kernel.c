/* Join kernel gates: the generated kernel, not just the reference.
 *
 * Every case runs under an alarm: a kernel that loops (a full hash table with no
 * empty slot, a partition mask that does not match its slice) must fail the gate
 * in seconds, not stall a shell for minutes. That failure mode cost this project
 * three interactive timeouts; it is a test now.
 */

#include "aigen_join.h"

#include <llvm-c/Core.h>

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
}

/* Synthetic tables: `orders` orders and four line items each, with a documented
 * date split so the expected group count is known. */
#define ORDERS 3000
#define ITEMS (ORDERS * 4)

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
static int32_t order_date[ORDERS];
static int32_t priority[ORDERS];
static int32_t line_key[ITEMS];
static int32_t ship_date[ITEMS];
static double price[ITEMS];
static double discount[ITEMS];

static int build_tables(const char *build_path, const char *probe_path) {
  const char *build_names[3] = {"o_orderkey", "o_orderdate", "o_shippriority"};
  const aigen_column_type build_types[3] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_I32};
  const void *build_data[3] = {order_key, order_date, priority};
  const uint64_t build_bytes[3] = {sizeof order_key, sizeof order_date,
                                   sizeof priority};
  const char *probe_names[4] = {"l_orderkey", "l_shipdate", "l_extendedprice",
                                "l_discount"};
  const aigen_column_type probe_types[4] = {AIGEN_TYPE_I32, AIGEN_TYPE_I32,
                                            AIGEN_TYPE_F64, AIGEN_TYPE_F64};
  const void *probe_data[4] = {line_key, ship_date, price, discount};
  const uint64_t probe_bytes[4] = {sizeof line_key, sizeof ship_date,
                                   sizeof price, sizeof discount};
  int index;
  for (index = 0; index < ORDERS; ++index) {
    order_key[index] = index + 1;
    /* Half the orders are before the cutoff, half after. */
    order_date[index] = index < ORDERS / 2 ? 100 : 400;
    priority[index] = index % 4;
  }
  for (index = 0; index < ITEMS; ++index) {
    const int order = index / 4;
    line_key[index] = order + 1;
    ship_date[index] = 500 + (index % 7);
    price[index] = 10.0 + (double)(index % 5);
    discount[index] = 0.01 * (double)(index % 11);
  }
  return write_table(build_path, build_names, build_types, build_data,
                     build_bytes, ORDERS, 3) &&
         write_table(probe_path, probe_names, probe_types, probe_data,
                     probe_bytes, ITEMS, 4);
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
    aigen_dataset_close(&build);
    aigen_dataset_close(&probe);
    return 0;
  }

  /* Oracle: one plan, no partitioning. */
  {
    aigen_join_plan oracle_plan = plan;
    oracle_plan.table_capacity = capacity;
    oracle_plan.partition_count = 1;
    reference = calloc(capacity, sizeof *reference);
    if (reference == NULL)
      return 0;
    if (aigen_join_reference(&oracle_plan, &build, &probe, reference, &stats,
                             err, errlen) != AIGEN_OK) {
      free(reference);
      return 0;
    }
  }

  memset(&config, 0, sizeof config);
  config.max_object_bytes = 4u << 20;
  config.opt_level = 3;
  if (jitkit_create(&config, &engine, err, errlen) != JITKIT_OK)
    return 0;
  publish_runtime_symbols(engine, err, errlen);
  context = LLVMContextCreate();
  module = aigen_join_codegen_build(&plan, &layout, context, &problem);
  if (module != NULL && getenv("AIGEN_DUMP_IR") != NULL) {
    char *text = LLVMPrintModuleToString(module);
    fprintf(stderr, "%s\n", text);
    LLVMDisposeMessage(text);
  }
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
  mine = calloc(capacity, sizeof *mine);
  if (keys == NULL || sums == NULL || counts == NULL || carried == NULL ||
      mine == NULL) {
    free(reference);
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
    io[partition].partition_index = partition;
    io[partition].partition_count = partitions;
    io[partition].keys = keys + (size_t)partition * per;
    io[partition].sums = sums + (size_t)partition * per * AIGEN_JOIN_MAX_AGGS;
    io[partition].counts = counts + (size_t)partition * per;
    io[partition].carried = carried + (size_t)partition * per * AIGEN_JOIN_MAX_CARRIED;
    for (index = 0; index < layout.build_predicate_count; ++index)
      io[partition].build_predicate_columns[index] =
          aigen_column_bytes(&build, layout.build_predicates[index]);
    for (index = 0; index < layout.probe_predicate_count; ++index)
      io[partition].probe_predicate_columns[index] =
          aigen_column_bytes(&probe, layout.probe_predicates[index]);
    for (index = 0; index < layout.carried_count; ++index)
      io[partition].carried_columns[index] =
          aigen_column_bytes(&build, layout.carried[index]);
    for (index = 0; index < layout.probe_column_count; ++index)
      io[partition].probe_columns[index] =
          aigen_column_bytes(&probe, layout.probe_columns[index]);
  }

  /* Serial on purpose: the gate is about correctness of the partitioning, and a
   * thread schedule would only add nondeterminism. */
  for (partition = 0; partition < partitions; ++partition)
    ((void (*)(aigen_join_io *))entry)(&io[partition]);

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
  free(mine);
  free(reference);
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

int main(void) {
  char err[512] = {0};
  int exact = 0;
  int groups = 0;
  int failures = 0;

  signal(SIGALRM, on_alarm);
  printf("ai-gen join kernel gates (llvm %s)\n", jitkit_llvm_version());
  CHECK(build_tables("build/test_join_kernel_build.aigen",
                     "build/test_join_kernel_probe.aigen"),
        "synthetic tables written");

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
