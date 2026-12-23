/* Join harness: load two tables, run the reference pipeline, time it.
 *
 * The generated kernel for joins is the next milestone; this driver exists so the
 * pipeline stage that *is* implemented -- plan validation, the hash join, the
 * answer digest -- is measured and gated now, against DuckDB, on the same data.
 * It also fixes the ABI the generated kernel will have to satisfy.
 */

#include "aigen_join.h"

#include <llvm-c/Core.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "aigen_autobench_metrics.h"
#include "aigen_join_codegen.h"
#include "jitkit.h"
#include "jitkit_ir.h"

#define AIGEN_JOIN_ANSWER_BYTES (1u << 20)

/* The lane resolves only published symbols; LLVM lowers clears to memset. */
static void publish_runtime_symbols(jitkit_engine *engine, char *err,
                                    size_t errlen) {
  (void)jitkit_add_host_symbol(engine, "memset", (void *)&memset, err, errlen);
  (void)jitkit_add_host_symbol(engine, "memcpy", (void *)&memcpy, err, errlen);
  (void)jitkit_add_host_symbol(engine, "aigen_semi_filter_mask32",
                               (void *)&aigen_semi_filter_mask32, err,
                               errlen);
}

static uint64_t now_ns(void) {
  struct timespec value;
  clock_gettime(CLOCK_MONOTONIC, &value);
  return (uint64_t)value.tv_sec * 1000000000ull + (uint64_t)value.tv_nsec;
}

static int compare_join_groups(const void *left, const void *right) {
  const aigen_join_group *a = left;
  const aigen_join_group *b = right;
  if (a->key < b->key)
    return -1;
  if (a->key > b->key)
    return 1;
  return 0;
}

/* What this run will allocate, printed before it allocates: the previous version
 * of this harness died in swap on SF1 because nobody had done that arithmetic. */
static size_t byte_budget(uint32_t capacity) {
  return (size_t)capacity *
         (sizeof(aigen_join_group) * 3 + sizeof(uint32_t) +
          AIGEN_JOIN_MAX_AGGS * sizeof(double) + sizeof(uint64_t) +
          AIGEN_JOIN_MAX_CARRIED * sizeof(int32_t));
}

static int cmp_u64(const void *left, const void *right) {
  const uint64_t a = *(const uint64_t *)left;
  const uint64_t b = *(const uint64_t *)right;
  return a < b ? -1 : (a > b ? 1 : 0);
}

/* TPC-H Q3: orders joined with lineitem on orderkey, an order-date bound on the
 * build side, a ship-date bound on the probe side, revenue grouped by order. */
static aigen_join_plan q3_plan(uint32_t capacity) {
  static const aigen_expr discount = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_discount"};
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice"};
  static const aigen_expr one = {.kind = AIGEN_EXPR_CONST, .constant = 1.0};
  static aigen_expr minus_discount;
  static aigen_expr revenue;
  static aigen_join_plan plan;

  minus_discount.kind = AIGEN_EXPR_SUB;
  minus_discount.left = &one;
  minus_discount.right = &discount;
  revenue.kind = AIGEN_EXPR_MUL;
  revenue.left = &price;
  revenue.right = &minus_discount;

  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_orderkey";
  plan.build.predicates[0].column = "o_orderdate";
  plan.build.predicates[0].op = AIGEN_CMP_LT;
  plan.build.predicates[0].value_int = 9203; /* 1995-03-15 */
  plan.build.predicate_count = 1;
  plan.probe.key_column = "l_orderkey";
  plan.probe.predicates[0].column = "l_shipdate";
  plan.probe.predicates[0].op = AIGEN_CMP_GT;
  plan.probe.predicates[0].value_int = 9203;
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregates[1].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 2;
  plan.carried_columns[0] = "o_orderdate";
  plan.carried_columns[1] = "o_shippriority";
  plan.carried_count = 2;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  /* Measured to lose on this shape (feedback/0014): a runtime filter costs a
   * bitmap cache miss per probe row and saves a chain that is already ~1 step.
   * It stays selectable because the trade flips when the table is much larger. */
  plan.runtime_filter = 0;
  plan.bloom_bits = 1u << 23; /* 1 MiB: about 2.6% false positive at SF1 */
  plan.blocked_bloom = 1;
  plan.hoist_pointers = 1;
  return plan;
}

/* TPC-H Q4: orders date quarter range, lineitem commit<receipt predicate,
 * count qualifying orders per order priority. The outer priority fold is
 * applied to the build-keyed groups by the harness, just as the SQL groups
 * the EXISTS-qualified orders. */
static aigen_join_plan q4_plan(uint32_t capacity) {
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_orderkey";
  plan.build.predicates[0].column = "o_orderdate";
  plan.build.predicates[0].op = AIGEN_CMP_GE;
  plan.build.predicates[0].value_int = 8582; /* 1993-07-01 */
  plan.build.predicates[1].column = "o_orderdate";
  plan.build.predicates[1].op = AIGEN_CMP_LT;
  plan.build.predicates[1].value_int = 8674; /* 1993-10-01 */
  plan.build.predicate_count = 2;
  plan.probe.key_column = "l_orderkey";
  plan.probe.predicates[0].column = "l_commitdate";
  plan.probe.predicates[0].op = AIGEN_CMP_LT;
  plan.probe.predicates[0].right_column = "l_receiptdate";
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 1;
  plan.carried_columns[0] = "o_orderpriority";
  plan.carried_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q4_answer(const aigen_join_group *groups, size_t capacity,
                             char *out, size_t outlen) {
  unsigned long long counts[128] = {0};
  size_t index;
  int code;
  size_t used = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index) {
    if (groups[index].key == 0 || groups[index].count == 0)
      continue;
    code = groups[index].carried[0];
    if (code >= 0 && code < 128)
      counts[code] += 1;
  }
  for (code = 32; code < 127; ++code) {
    if (counts[code] == 0)
      continue;
    if (out != NULL && outlen > 0 && used + 32 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%c:%llu ", code,
                               counts[code]);
  }
}


/* TPC-H Q14: part dimension joined to lineitem on partkey for one shipdate
 * month; promo elements are the build side filtered by p_type prefix P. The
 * harness folds part-keyed revenue atoms (price cents * complement percent). */
static aigen_join_plan q14_plan(uint32_t capacity, int promo_only) {
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice"};
  static const aigen_expr discount = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_discount"};
  static const aigen_expr hundred = {.kind = AIGEN_EXPR_CONST,
                                     .constant = 100.0};
  static aigen_expr complement;
  static aigen_expr revenue;
  static aigen_join_plan plan;
  complement.kind = AIGEN_EXPR_SUB;
  complement.left = &hundred;
  complement.right = &discount;
  revenue.kind = AIGEN_EXPR_MUL;
  revenue.left = &price;
  revenue.right = &complement;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "p_partkey";
  if (promo_only) {
    plan.build.predicates[0].column = "p_promo";
    plan.build.predicates[0].op = AIGEN_CMP_EQ;
    plan.build.predicates[0].value_int = 'P';
    plan.build.predicate_count = 1;
  }
  plan.probe.key_column = "l_partkey";
  if (getenv("AIGEN_Q14_RAW_PRED") == NULL) {
    /* Row-local predicate closure exported as one i32 flag; raw predicates
     * remain available for paired A/B diagnostics. */
    plan.probe.predicates[0].column = "l_q14_qualifies";
    plan.probe.predicates[0].op = AIGEN_CMP_EQ;
    plan.probe.predicates[0].value_int = 1;
    plan.probe.predicate_count = 1;
  } else {
    plan.probe.predicates[0].column = "l_shipdate";
    plan.probe.predicates[0].op = AIGEN_CMP_GE;
    plan.probe.predicates[0].value_int = 9374; /* 1995-09-01 */
    plan.probe.predicates[1].column = "l_shipdate";
    plan.probe.predicates[1].op = AIGEN_CMP_LT;
    plan.probe.predicates[1].value_int = 9404; /* 1995-10-01 */
    plan.probe.predicate_count = 2;
  }
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregate_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

/* Single-pass Q14: carry p_promo from the build row and gate the promo SUM
 * on carried p_promo == 'P'; one probe scan computes total and promo atoms. */
static aigen_join_plan q14_single_plan(uint32_t capacity) {
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice"};
  static const aigen_expr discount = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_discount"};
  static const aigen_expr hundred = {.kind = AIGEN_EXPR_CONST,
                                     .constant = 100.0};
  static aigen_expr complement;
  static aigen_expr revenue;
  static aigen_join_plan plan;
  complement.kind = AIGEN_EXPR_SUB;
  complement.left = &hundred;
  complement.right = &discount;
  revenue.kind = AIGEN_EXPR_MUL;
  revenue.left = &price;
  revenue.right = &complement;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "p_partkey";
  plan.probe.key_column = "l_partkey";
  if (getenv("AIGEN_Q14_RAW_PRED") == NULL) {
    plan.probe.predicates[0].column = "l_q14_qualifies";
    plan.probe.predicates[0].op = AIGEN_CMP_EQ;
    plan.probe.predicates[0].value_int = 1;
    plan.probe.predicate_count = 1;
  } else {
    plan.probe.predicates[0].column = "l_shipdate";
    plan.probe.predicates[0].op = AIGEN_CMP_GE;
    plan.probe.predicates[0].value_int = 9374;
    plan.probe.predicates[1].column = "l_shipdate";
    plan.probe.predicates[1].op = AIGEN_CMP_LT;
    plan.probe.predicates[1].value_int = 9404;
    plan.probe.predicate_count = 2;
  }
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregates[1].kind = AIGEN_AGG_SUM;
  plan.aggregates[1].value = &revenue;
  plan.aggregates[1].gate_column = "p_promo";
  plan.aggregates[1].gate_op = AIGEN_CMP_EQ;
  plan.aggregates[1].gate_value = 'P';
  plan.aggregate_count = 2;
  plan.carried_columns[0] = "p_promo";
  plan.carried_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q14_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen, int single_pass) {
  double total = 0.0, promo = 0.0;
  size_t index;
  for (index = 0; index < capacity; ++index) {
    if (groups[index].key != 0) {
      total += groups[index].sums[0];
      if (single_pass)
        promo += groups[index].sums[1];
    }
  }
  unsigned long long total_atoms = (unsigned long long)(total + 0.5);
  unsigned long long promo_atoms = (unsigned long long)(promo + 0.5);
  if (out != NULL && outlen > 0) {
    if (single_pass)
      snprintf(out, outlen, "%llu:%llu", total_atoms, promo_atoms);
    else
      snprintf(out, outlen, "%llu", total_atoms);
  }
}

/* TPC-H Q15: supplier joined to the Q1-1996 lineitem revenue view on suppkey.
 * The harness folds supplier-keyed revenue atoms to the maximum-revenue winner,
 * matching the standard query's max() predicate and s_suppkey ordering. */
static aigen_join_plan q15_plan(uint32_t capacity) {
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice"};
  static const aigen_expr discount = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_discount"};
  static const aigen_expr hundred = {.kind = AIGEN_EXPR_CONST,
                                     .constant = 100.0};
  static aigen_expr complement;
  static aigen_expr revenue;
  static aigen_join_plan plan;
  complement.kind = AIGEN_EXPR_SUB;
  complement.left = &hundred;
  complement.right = &discount;
  revenue.kind = AIGEN_EXPR_MUL;
  revenue.left = &price;
  revenue.right = &complement;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "s_suppkey";
  plan.probe.key_column = "l_suppkey";
  if (getenv("AIGEN_Q15_RAW_PRED") == NULL) {
    plan.probe.predicates[0].column = "l_q15_qualifies";
    plan.probe.predicates[0].op = AIGEN_CMP_EQ;
    plan.probe.predicates[0].value_int = 1;
    plan.probe.predicate_count = 1;
  } else {
    plan.probe.predicates[0].column = "l_shipdate";
    plan.probe.predicates[0].op = AIGEN_CMP_GE;
    plan.probe.predicates[0].value_int = 9496; /* 1996-01-01 */
    plan.probe.predicates[1].column = "l_shipdate";
    plan.probe.predicates[1].op = AIGEN_CMP_LT;
    plan.probe.predicates[1].value_int = 9587; /* 1996-04-01 */
    plan.probe.predicate_count = 2;
  }
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregate_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q15_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  unsigned long long best = 0;
  int32_t best_key = 0;
  size_t index;
  for (index = 0; index < capacity; ++index) {
    unsigned long long atoms;
    int32_t key;
    if (groups[index].key <= 0 || groups[index].count == 0)
      continue;
    atoms = (unsigned long long)(groups[index].sums[0] + 0.5);
    key = groups[index].key;
    if (atoms > best || (atoms == best && (best_key == 0 || key < best_key))) {
      best = atoms;
      best_key = key;
    }
  }
  if (out != NULL && outlen > 0)
    snprintf(out, outlen, "%d:%llu", (int)best_key, best);
}

/* TPC-H Q10: orders in one quarter joined to 'R' returnflag lineitems, grouped
 * by order and folded by carried o_custkey to the top-20 customer revenue
 * winners. Revenue uses the same exact scale-10000 atom convention. */
static aigen_join_plan q10_plan(uint32_t capacity) {
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice"};
  static const aigen_expr discount = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_discount"};
  static const aigen_expr hundred = {.kind = AIGEN_EXPR_CONST,
                                     .constant = 100.0};
  static aigen_expr complement;
  static aigen_expr revenue;
  static aigen_join_plan plan;
  complement.kind = AIGEN_EXPR_SUB;
  complement.left = &hundred;
  complement.right = &discount;
  revenue.kind = AIGEN_EXPR_MUL;
  revenue.left = &price;
  revenue.right = &complement;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_orderkey";
  plan.build.predicates[0].column = "o_orderdate";
  plan.build.predicates[0].op = AIGEN_CMP_GE;
  plan.build.predicates[0].value_int = 8674; /* 1993-10-01 */
  plan.build.predicates[1].column = "o_orderdate";
  plan.build.predicates[1].op = AIGEN_CMP_LT;
  plan.build.predicates[1].value_int = 8766; /* 1994-01-01 */
  plan.build.predicate_count = 2;
  plan.probe.key_column = "l_orderkey";
  plan.probe.predicates[0].column = "l_returnflag";
  plan.probe.predicates[0].op = AIGEN_CMP_EQ;
  plan.probe.predicates[0].value_int = 'R';
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregate_count = 1;
  plan.carried_columns[0] = "o_custkey";
  plan.carried_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

typedef struct q10_entry {
  int32_t key;
  unsigned long long atoms;
} q10_entry;

static int compare_q10_entries(const void *left, const void *right) {
  const q10_entry *a = left;
  const q10_entry *b = right;
  if (a->atoms != b->atoms)
    return a->atoms < b->atoms ? 1 : -1;
  if (a->key != b->key)
    return a->key < b->key ? -1 : 1;
  return 0;
}

static void format_q10_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  int32_t max_key = 0;
  unsigned long long *revenue;
  q10_entry *entries;
  size_t count = 0;
  size_t index;
  size_t used = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index) {
    if (groups[index].key <= 0 || groups[index].count == 0)
      continue;
    if (groups[index].carried[0] > max_key)
      max_key = groups[index].carried[0];
  }
  if (max_key <= 0 || out == NULL || outlen == 0)
    return;
  revenue = calloc((size_t)max_key + 1, sizeof *revenue);
  entries = calloc((size_t)max_key + 1, sizeof *entries);
  if (revenue == NULL || entries == NULL) {
    free(revenue);
    free(entries);
    return;
  }
  for (index = 0; index < capacity; ++index) {
    int32_t customer;
    if (groups[index].key <= 0 || groups[index].count == 0)
      continue;
    customer = groups[index].carried[0];
    if (customer <= 0)
      continue;
    revenue[customer] += (unsigned long long)(groups[index].sums[0] + 0.5);
  }
  for (index = 1; index <= (size_t)max_key; ++index)
    if (revenue[index] > 0) {
      entries[count].key = (int32_t)index;
      entries[count].atoms = revenue[index];
      count += 1;
    }
  qsort(entries, count, sizeof *entries, compare_q10_entries);
  for (index = 0; index < count && index < 20; ++index) {
    if (used + 32 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%s%d:%llu",
                               index == 0 ? "" : " ", (int)entries[index].key,
                               entries[index].atoms);
  }
  free(revenue);
  free(entries);
}

/* TPC-H Q19: one conjunctive OR branch joins a brand/container/size-filtered
 * part build to quantity/shipmode/shipinstruct-filtered lineitems. The harness
 * runs three mutually exclusive brand branches and sums their exact atoms. */
static aigen_join_plan q19_plan(uint32_t capacity, int branch) {
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice"};
  static const aigen_expr discount = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_discount"};
  static const aigen_expr hundred = {.kind = AIGEN_EXPR_CONST,
                                     .constant = 100.0};
  static const int brand_codes[3] = {12, 23, 34};
  static const int container_classes[3] = {1, 2, 3};
  static const int size_limits[3] = {6, 11, 16};
  static const int quantity_lower[3] = {100, 1000, 2000};
  static const int quantity_upper[3] = {1101, 2001, 3001};
  static aigen_expr complement;
  static aigen_expr revenue;
  static aigen_join_plan plan;
  int index = branch - 1;
  complement.kind = AIGEN_EXPR_SUB;
  complement.left = &hundred;
  complement.right = &discount;
  revenue.kind = AIGEN_EXPR_MUL;
  revenue.left = &price;
  revenue.right = &complement;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "p_partkey";
  plan.build.predicates[0].column = "p_brand_code";
  plan.build.predicates[0].op = AIGEN_CMP_EQ;
  plan.build.predicates[0].value_int = brand_codes[index];
  plan.build.predicates[1].column = "p_container_class";
  plan.build.predicates[1].op = AIGEN_CMP_EQ;
  plan.build.predicates[1].value_int = container_classes[index];
  plan.build.predicates[2].column = "p_size";
  plan.build.predicates[2].op = AIGEN_CMP_GE;
  plan.build.predicates[2].value_int = 1;
  plan.build.predicates[3].column = "p_size";
  plan.build.predicates[3].op = AIGEN_CMP_LT;
  plan.build.predicates[3].value_int = size_limits[index];
  plan.build.predicate_count = 4;
  plan.probe.key_column = "l_partkey";
  plan.probe.predicates[0].column = "l_quantity_cents";
  plan.probe.predicates[0].op = AIGEN_CMP_GE;
  plan.probe.predicates[0].value_int = quantity_lower[index];
  plan.probe.predicates[1].column = "l_quantity_cents";
  plan.probe.predicates[1].op = AIGEN_CMP_LT;
  plan.probe.predicates[1].value_int = quantity_upper[index];
  plan.probe.predicates[2].column = "l_shipmode_prefix";
  plan.probe.predicates[2].op = AIGEN_CMP_EQ;
  plan.probe.predicates[2].value_int = 'A';
  plan.probe.predicates[3].column = "l_shipinstruct_prefix";
  plan.probe.predicates[3].op = AIGEN_CMP_EQ;
  plan.probe.predicates[3].value_int = 'D';
  plan.probe.predicate_count = 4;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregate_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

/* Q19 combined single-pass plan: the mutually exclusive OR branches are
 * folded into one exact part union flag and one row-local lineitem
 * qualification flag by the exporter, so the join scans lineitem once instead
 * of three times and lets data selectivity choose the sparse admission path. */
static aigen_join_plan q19_single_plan(uint32_t capacity) {
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice"};
  static const aigen_expr discount = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_discount"};
  static const aigen_expr hundred = {.kind = AIGEN_EXPR_CONST,
                                     .constant = 100.0};
  static aigen_expr complement;
  static aigen_expr revenue;
  static aigen_join_plan plan;
  complement.kind = AIGEN_EXPR_SUB;
  complement.left = &hundred;
  complement.right = &discount;
  revenue.kind = AIGEN_EXPR_MUL;
  revenue.left = &price;
  revenue.right = &complement;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "p_partkey";
  plan.build.predicates[0].column = "p_q19_match";
  plan.build.predicates[0].op = AIGEN_CMP_EQ;
  plan.build.predicates[0].value_int = 1;
  plan.build.predicate_count = 1;
  plan.probe.key_column = "l_partkey";
  plan.probe.predicates[0].column = "l_q19_qualifies";
  plan.probe.predicates[0].op = AIGEN_CMP_EQ;
  plan.probe.predicates[0].value_int = 1;
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregate_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q19_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  double total = 0.0;
  size_t index;
  for (index = 0; index < capacity; ++index)
    if (groups[index].key != 0)
      total += groups[index].sums[0];
  if (out != NULL && outlen > 0)
    snprintf(out, outlen, "%llu", (unsigned long long)(total + 0.5));
}

/* TPC-H Q22: seven country-code build groups joined to customers carrying a
 * row-local qualification flag that folds the country list, global average
 * balance threshold and no-orders-in-1993 anti-join. COUNT and SUM balance
 * cents are emitted per country code in ascending order. */
static aigen_join_plan q22_plan(uint32_t capacity) {
  static const aigen_expr balance = {.kind = AIGEN_EXPR_COLUMN,
                                     .column = "c_acctbal_cents"};
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "c_cntrycode";
  plan.probe.key_column = "c_cntrycode";
  plan.probe.predicates[0].column = "c_q22_qualifies";
  plan.probe.predicates[0].op = AIGEN_CMP_EQ;
  plan.probe.predicates[0].value_int = 1;
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_COUNT;
  plan.aggregates[1].kind = AIGEN_AGG_SUM;
  plan.aggregates[1].value = &balance;
  plan.aggregate_count = 2;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q22_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  unsigned long long counts[100] = {0};
  unsigned long long totals[100] = {0};
  size_t used = 0;
  size_t index;
  int code;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index) {
    if (groups[index].key <= 0 || groups[index].key >= 100 ||
        groups[index].count == 0)
      continue;
    code = groups[index].key;
    counts[code] += (unsigned long long)groups[index].count;
    totals[code] += (unsigned long long)(groups[index].sums[1] + 0.5);
  }
  for (code = 0; code < 100; ++code) {
    if (counts[code] == 0)
      continue;
    if (out != NULL && outlen > 0 && used + 64 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%s%d:%llu:%llu",
                               used == 0 ? "" : " ", code, counts[code],
                               totals[code]);
  }
}

/* TPC-H Q9: the exporter joins the six tables over raw mirrors, preserving the
 * green-part filter and exact scale-10000 profit atoms. The generic kernel
 * joins 175 nation-rank/year build groups to all lineitem rows filtered by the
 * green flag and sums profit per group; key ascending is nation asc, year desc. */
static aigen_join_plan q9_plan(uint32_t capacity) {
  static const aigen_expr profit = {.kind = AIGEN_EXPR_COLUMN,
                                    .column = "l_q9_amount_atoms"};
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "g_q9_key";
  plan.probe.key_column = "l_q9_group_key";
  plan.probe.predicates[0].column = "l_q9_green";
  plan.probe.predicates[0].op = AIGEN_CMP_EQ;
  plan.probe.predicates[0].value_int = 1;
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &profit;
  plan.aggregate_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q9_answer(const aigen_join_group *groups, size_t capacity,
                             char *out, size_t outlen) {
  long long totals[256] = {0};
  int seen[256] = {0};
  size_t used = 0;
  size_t index;
  int key;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index) {
    double value;
    if (groups[index].key <= 0 || groups[index].key >= 256 ||
        groups[index].count == 0)
      continue;
    value = groups[index].sums[0];
    totals[groups[index].key] +=
        (long long)(value >= 0.0 ? value + 0.5 : value - 0.5);
    seen[groups[index].key] = 1;
  }
  for (key = 1; key < 256; ++key) {
    int raw;
    int rank;
    int year;
    if (!seen[key])
      continue;
    raw = key - 1;
    rank = raw / 8;
    year = 1998 - (raw % 8);
    if (out != NULL && outlen > 0 && used + 64 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%s%d:%d:%lld",
                               used == 0 ? "" : " ", rank, year,
                               totals[key]);
  }
}

/* TPC-H Q16: dense brand/type/size groups carry their rank labels; the probe
 * side is the exported distinct (group, supplier) pair stream, so generic COUNT
 * yields COUNT(DISTINCT ps_suppkey) after the bad-supplier anti-join. */
typedef struct {
  int32_t key;
  int32_t brand;
  int32_t type;
  int32_t size;
  unsigned long long count;
} q16_entry;

static aigen_join_plan q16_plan(uint32_t capacity) {
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "g_q16_key";
  plan.probe.key_column = "p_q16_group_key";
  plan.aggregates[0].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 1;
  plan.carried_columns[0] = "g_q16_brand_rank";
  plan.carried_columns[1] = "g_q16_type_rank";
  plan.carried_columns[2] = "g_q16_size";
  plan.carried_count = 3;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static int compare_q16_entries(const void *left, const void *right) {
  const q16_entry *a = left;
  const q16_entry *b = right;
  if (a->count != b->count)
    return a->count < b->count ? 1 : -1;
  if (a->brand != b->brand)
    return a->brand < b->brand ? -1 : 1;
  if (a->type != b->type)
    return a->type < b->type ? -1 : 1;
  if (a->size != b->size)
    return a->size < b->size ? -1 : 1;
  if (a->key != b->key)
    return a->key < b->key ? -1 : 1;
  return 0;
}

static void format_q16_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  q16_entry *entries;
  size_t count = 0;
  size_t index;
  size_t used = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index)
    if (groups[index].key > 0 && groups[index].count > 0)
      count += 1;
  if (count == 0)
    return;
  entries = calloc(count, sizeof *entries);
  if (entries == NULL)
    return;
  count = 0;
  for (index = 0; index < capacity; ++index) {
    if (groups[index].key <= 0 || groups[index].count == 0)
      continue;
    entries[count].key = groups[index].key;
    entries[count].brand = groups[index].carried[0];
    entries[count].type = groups[index].carried[1];
    entries[count].size = groups[index].carried[2];
    entries[count].count = (unsigned long long)groups[index].count;
    count += 1;
  }
  qsort(entries, count, sizeof *entries, compare_q16_entries);
  for (index = 0; index < count; ++index) {
    if (out != NULL && outlen > 0 && used + 64 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%s%d:%d:%d:%llu",
                               index == 0 ? "" : " ", (int)entries[index].brand,
                               (int)entries[index].type,
                               (int)entries[index].size,
                               entries[index].count);
  }
  free(entries);
}

/* TPC-H Q21: the build side holds Saudi suppliers keyed by suppkey and carries
 * the lexicographic supplier-name rank. The probe side holds one row per
 * qualifying late lineitem after the per-order EXISTS/NOT EXISTS closure, so
 * generic COUNT yields numwait per supplier; the formatter emits the exact
 * top-100 ordered by count descending then supplier name ascending. */
typedef struct {
  int32_t key;
  int32_t name_rank;
  unsigned long long count;
} q21_entry;

static aigen_join_plan q21_plan(uint32_t capacity) {
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "g_q21_key";
  plan.probe.key_column = "p_q21_suppkey";
  plan.aggregates[0].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 1;
  plan.carried_columns[0] = "g_q21_name_rank";
  plan.carried_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static int compare_q21_entries(const void *left, const void *right) {
  const q21_entry *a = left;
  const q21_entry *b = right;
  if (a->count != b->count)
    return a->count < b->count ? 1 : -1;
  if (a->name_rank != b->name_rank)
    return a->name_rank < b->name_rank ? -1 : 1;
  if (a->key != b->key)
    return a->key < b->key ? -1 : 1;
  return 0;
}

static void format_q21_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  q21_entry *entries;
  size_t count = 0;
  size_t index;
  size_t limit;
  size_t used = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index)
    if (groups[index].key > 0 && groups[index].count > 0)
      count += 1;
  if (count == 0)
    return;
  entries = calloc(count, sizeof *entries);
  if (entries == NULL)
    return;
  count = 0;
  for (index = 0; index < capacity; ++index) {
    if (groups[index].key <= 0 || groups[index].count == 0)
      continue;
    entries[count].key = groups[index].key;
    entries[count].name_rank = groups[index].carried[0];
    entries[count].count = (unsigned long long)groups[index].count;
    count += 1;
  }
  qsort(entries, count, sizeof *entries, compare_q21_entries);
  limit = count < 100 ? count : 100;
  for (index = 0; index < limit; ++index) {
    if (out != NULL && outlen > 0 && used + 64 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%s%d:%llu",
                               index == 0 ? "" : " ",
                               (int)entries[index].name_rank,
                               entries[index].count);
  }
  free(entries);
}

/* TPC-H Q20: the build side holds Canadian suppliers keyed by suppkey and
 * carries lexicographic supplier-name and supplier-address ranks. The probe
 * side holds one distinct supplier key per nested forest-part and 1994
 * quantity-threshold membership, so generic COUNT keeps the qualifying
 * Canadian suppliers; the formatter emits name-rank:address-rank ordered by
 * supplier name ascending. */
typedef struct {
  int32_t name_rank;
  int32_t addr_rank;
  unsigned long long count;
} q20_entry;

static aigen_join_plan q20_plan(uint32_t capacity) {
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "g_q20_key";
  plan.probe.key_column = "p_q20_suppkey";
  plan.aggregates[0].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 1;
  plan.carried_columns[0] = "g_q20_name_rank";
  plan.carried_columns[1] = "g_q20_addr_rank";
  plan.carried_count = 2;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static int compare_q20_entries(const void *left, const void *right) {
  const q20_entry *a = left;
  const q20_entry *b = right;
  return a->name_rank < b->name_rank
             ? -1
             : (a->name_rank > b->name_rank ? 1 : 0);
}

static void format_q20_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  q20_entry *entries;
  size_t count = 0;
  size_t index;
  size_t used = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index)
    if (groups[index].key > 0 && groups[index].count > 0)
      count += 1;
  if (count == 0)
    return;
  entries = calloc(count, sizeof *entries);
  if (entries == NULL)
    return;
  count = 0;
  for (index = 0; index < capacity; ++index) {
    if (groups[index].key <= 0 || groups[index].count == 0)
      continue;
    entries[count].name_rank = groups[index].carried[0];
    entries[count].addr_rank = groups[index].carried[1];
    entries[count].count = (unsigned long long)groups[index].count;
    count += 1;
  }
  qsort(entries, count, sizeof *entries, compare_q20_entries);
  for (index = 0; index < count; ++index) {
    if (out != NULL && outlen > 0 && used + 64 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%s%d:%d",
                               index == 0 ? "" : " ",
                               (int)entries[index].name_rank,
                               (int)entries[index].addr_rank);
  }
  free(entries);
}

/* TPC-H Q2: the build side holds per-part European argmin winner rows keyed
 * by a deterministic winner key; carried columns pack exact supplier account
 * balance cents, supplier-name rank, nation-name rank, manufacturer rank and
 * part key. Generic COUNT keeps the winner rows and the formatter emits the
 * exact top-100 ordered by acctbal descending, nation, supplier name, part. */
typedef struct {
  int32_t acctbal_cents;
  int32_t name_rank;
  int32_t nation_rank;
  int32_t partkey;
  int32_t mfgr_rank;
} q2_row;

static aigen_join_plan q2_plan(uint32_t capacity) {
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "g_q2_key";
  plan.probe.key_column = "p_q2_key";
  plan.aggregates[0].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 1;
  plan.carried_columns[0] = "g_q2_acctbal_cents";
  plan.carried_columns[1] = "g_q2_packed";
  plan.carried_columns[2] = "g_q2_partkey";
  plan.carried_count = 3;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static int compare_q2_rows(const void *left, const void *right) {
  const q2_row *a = left;
  const q2_row *b = right;
  if (a->acctbal_cents != b->acctbal_cents)
    return a->acctbal_cents < b->acctbal_cents ? 1 : -1;
  if (a->nation_rank != b->nation_rank)
    return a->nation_rank < b->nation_rank ? -1 : 1;
  if (a->name_rank != b->name_rank)
    return a->name_rank < b->name_rank ? -1 : 1;
  if (a->partkey != b->partkey)
    return a->partkey < b->partkey ? -1 : 1;
  if (a->mfgr_rank != b->mfgr_rank)
    return a->mfgr_rank < b->mfgr_rank ? -1 : 1;
  return 0;
}

static void format_q2_answer(const aigen_join_group *groups, size_t capacity,
                             char *out, size_t outlen) {
  q2_row *rows;
  size_t count = 0;
  size_t limit;
  size_t index;
  size_t used = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index)
    if (groups[index].key > 0 && groups[index].count > 0)
      count += 1;
  if (count == 0)
    return;
  rows = calloc(count, sizeof *rows);
  if (rows == NULL)
    return;
  count = 0;
  for (index = 0; index < capacity; ++index) {
    int32_t packed;
    if (groups[index].key <= 0 || groups[index].count == 0)
      continue;
    packed = groups[index].carried[1];
    rows[count].acctbal_cents = groups[index].carried[0];
    rows[count].mfgr_rank = packed % 8;
    rows[count].nation_rank = (packed / 8) % 25;
    rows[count].name_rank = packed / 200;
    rows[count].partkey = groups[index].carried[2];
    count += 1;
  }
  qsort(rows, count, sizeof *rows, compare_q2_rows);
  limit = count < 100 ? count : 100;
  for (index = 0; index < limit; ++index) {
    if (out != NULL && outlen > 0 && used + 64 < outlen)
      used += (size_t)snprintf(out + used, outlen - used,
                               "%s%d:%d:%d:%d:%d", index == 0 ? "" : " ",
                               (int)rows[index].acctbal_cents,
                               (int)rows[index].name_rank,
                               (int)rows[index].nation_rank,
                               (int)rows[index].partkey,
                               (int)rows[index].mfgr_rank);
  }
  free(rows);
}

/* TPC-H Q12: pass 0 is the single-pass dual-indicator plan (SUM of 0/1 mail
 * and ship columns, selected by class >= 1); passes 1/2 are the legacy
 * single-shipmode COUNT passes kept for paired A/B diagnostics. */
static aigen_join_plan q12_plan(uint32_t capacity, int pass) {
  static const aigen_expr mail_indicator = {.kind = AIGEN_EXPR_COLUMN,
                                            .column = "l_mail_indicator"};
  static const aigen_expr ship_indicator = {.kind = AIGEN_EXPR_COLUMN,
                                            .column = "l_ship_indicator"};
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_orderkey";
  plan.build.predicates[0].column = "o_orderdate";
  plan.build.predicates[0].op = AIGEN_CMP_LT;
  plan.build.predicates[0].value_int = 9131; /* 1995-01-01 */
  plan.build.predicate_count = 1;
  plan.probe.key_column = "l_orderkey";
  if (pass == 0 && getenv("AIGEN_Q12_RAW_PRED") == NULL) {
    /* Row-local predicate closure exported as one i32 flag: the probe path
     * can use match masks and sparse native skip blocks instead of four
     * scalar predicates including two RHS column comparisons. */
    plan.probe.predicates[0].column = "l_q12_qualifies";
    plan.probe.predicates[0].op = AIGEN_CMP_EQ;
    plan.probe.predicates[0].value_int = 1;
    plan.probe.predicate_count = 1;
  } else {
    plan.probe.predicates[0].column = "l_shipmode_class";
    plan.probe.predicates[0].op = pass == 0 ? AIGEN_CMP_GE : AIGEN_CMP_EQ;
    plan.probe.predicates[0].value_int = pass == 0 ? 1 : pass;
    plan.probe.predicates[1].column = "l_receiptdate";
    plan.probe.predicates[1].op = AIGEN_CMP_GE;
    plan.probe.predicates[1].value_int = 8766; /* 1994-01-01 */
    plan.probe.predicates[2].column = "l_commitdate";
    plan.probe.predicates[2].op = AIGEN_CMP_LT;
    plan.probe.predicates[2].right_column = "l_receiptdate";
    plan.probe.predicates[3].column = "l_shipdate";
    plan.probe.predicates[3].op = AIGEN_CMP_LT;
    plan.probe.predicates[3].right_column = "l_commitdate";
    plan.probe.predicate_count = 4;
  }
  if (pass == 0) {
    plan.aggregates[0].kind = AIGEN_AGG_SUM;
    plan.aggregates[0].value = &mail_indicator;
    plan.aggregates[1].kind = AIGEN_AGG_SUM;
    plan.aggregates[1].value = &ship_indicator;
    plan.aggregate_count = 2;
  } else {
    plan.aggregates[0].kind = AIGEN_AGG_COUNT;
    plan.aggregate_count = 1;
  }
  plan.carried_columns[0] = "o_orderpriority";
  plan.carried_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q12_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen, int dual) {
  unsigned long long high = 0;
  unsigned long long low = 0;
  unsigned long long mail_high = 0;
  unsigned long long mail_low = 0;
  unsigned long long ship_high = 0;
  unsigned long long ship_low = 0;
  size_t index;
  for (index = 0; index < capacity; ++index) {
    if (groups[index].key == 0 || groups[index].count == 0)
      continue;
    if (dual) {
      unsigned long long mail_atoms =
          (unsigned long long)(groups[index].sums[0] + 0.5);
      unsigned long long ship_atoms =
          (unsigned long long)(groups[index].sums[1] + 0.5);
      if (groups[index].carried[0] <= '2') {
        mail_high += mail_atoms;
        ship_high += ship_atoms;
      } else {
        mail_low += mail_atoms;
        ship_low += ship_atoms;
      }
    } else if (groups[index].carried[0] <= '2') {
      high += (unsigned long long)groups[index].count;
    } else {
      low += (unsigned long long)groups[index].count;
    }
  }
  if (out != NULL && outlen > 0) {
    if (dual)
      snprintf(out, outlen, "%llu:%llu:%llu:%llu", mail_high, mail_low,
               ship_high, ship_low);
    else
      snprintf(out, outlen, "%llu:%llu", high, low);
  }
}

/* TPC-H Q8: one admitted pass joins 1995-1996 America-customer orders to
 * part-type/brazil-flagged lineitems, carrying the order year and summing
 * total and Brazil revenue atoms. */
static aigen_join_plan q8_plan(uint32_t capacity) {
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice"};
  static const aigen_expr discount = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_discount"};
  static const aigen_expr hundred = {.kind = AIGEN_EXPR_CONST,
                                     .constant = 100.0};
  static const aigen_expr brazil = {.kind = AIGEN_EXPR_COLUMN,
                                    .column = "l_brazil_indicator"};
  static aigen_expr complement;
  static aigen_expr revenue;
  static aigen_expr brazil_revenue;
  static aigen_join_plan plan;
  complement.kind = AIGEN_EXPR_SUB;
  complement.left = &hundred;
  complement.right = &discount;
  revenue.kind = AIGEN_EXPR_MUL;
  revenue.left = &price;
  revenue.right = &complement;
  brazil_revenue.kind = AIGEN_EXPR_MUL;
  brazil_revenue.left = &revenue;
  brazil_revenue.right = &brazil;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_orderkey";
  plan.build.predicates[0].column = "o_orderdate";
  plan.build.predicates[0].op = AIGEN_CMP_GE;
  plan.build.predicates[0].value_int = 9131; /* 1995-01-01 */
  plan.build.predicates[1].column = "o_orderdate";
  plan.build.predicates[1].op = AIGEN_CMP_LT;
  plan.build.predicates[1].value_int = 9862; /* 1997-01-01 */
  plan.build.predicates[2].column = "o_america_flag";
  plan.build.predicates[2].op = AIGEN_CMP_EQ;
  plan.build.predicates[2].value_int = 1;
  plan.build.predicate_count = 3;
  plan.probe.key_column = "l_orderkey";
  plan.probe.predicates[0].column = "l_part_type_flag";
  plan.probe.predicates[0].op = AIGEN_CMP_EQ;
  plan.probe.predicates[0].value_int = 1;
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregates[1].kind = AIGEN_AGG_SUM;
  plan.aggregates[1].value = &brazil_revenue;
  plan.aggregate_count = 2;
  plan.carried_columns[0] = "o_year";
  plan.carried_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q8_answer(const aigen_join_group *groups, size_t capacity,
                             char *out, size_t outlen) {
  unsigned long long totals[64] = {0};
  unsigned long long brazil[64] = {0};
  size_t index;
  size_t used = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index) {
    int year;
    size_t slot;
    if (groups[index].key == 0 || groups[index].count == 0)
      continue;
    year = groups[index].carried[0];
    if (year < 1990 || year >= 2054)
      continue;
    slot = (size_t)(year - 1990);
    totals[slot] += (unsigned long long)(groups[index].sums[0] + 0.5);
    brazil[slot] += (unsigned long long)(groups[index].sums[1] + 0.5);
  }
  for (index = 0; index < 64; ++index) {
    if (totals[index] == 0)
      continue;
    if (out != NULL && outlen > 0 && used + 48 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%s%llu:%llu:%llu",
                               used == 0 ? "" : " ", (unsigned long long)(1990 + index),
                               totals[index], brazil[index]);
  }
}

/* TPC-H Q11: full part build from the Germany-supplier partsupp value, with
 * the formatter applying the global 0.0001 threshold and ordering every
 * qualifying part by value descending (partkey tie-break). */
typedef struct {
  int32_t partkey;
  unsigned long long value_atoms;
} q11_row;

static aigen_join_plan q11_plan(uint32_t capacity) {
  static const aigen_expr value = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "ps_value_atoms"};
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "p_partkey";
  plan.probe.key_column = "ps_partkey";
  plan.probe.predicates[0].column = "ps_german";
  plan.probe.predicates[0].op = AIGEN_CMP_EQ;
  plan.probe.predicates[0].value_int = 1;
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &value;
  plan.aggregate_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static int q11_compare(const void *left, const void *right) {
  const q11_row *a = left;
  const q11_row *b = right;
  if (a->value_atoms != b->value_atoms)
    return a->value_atoms < b->value_atoms ? 1 : -1;
  if (a->partkey != b->partkey)
    return a->partkey < b->partkey ? -1 : 1;
  return 0;
}

static void format_q11_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  q11_row *rows;
  size_t count = 0;
  size_t kept = 0;
  size_t used = 0;
  size_t index;
  unsigned long long total = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index) {
    unsigned long long value;
    if (groups[index].key == 0 || groups[index].count == 0)
      continue;
    value = (unsigned long long)(groups[index].sums[0] + 0.5);
    if (value == 0)
      continue;
    total += value;
    ++count;
  }
  if (count == 0)
    return;
  rows = malloc(count * sizeof *rows);
  if (rows == NULL)
    return;
  count = 0;
  for (index = 0; index < capacity; ++index) {
    unsigned long long value;
    if (groups[index].key == 0 || groups[index].count == 0)
      continue;
    value = (unsigned long long)(groups[index].sums[0] + 0.5);
    if (value == 0)
      continue;
    rows[count].partkey = groups[index].key;
    rows[count].value_atoms = value;
    ++count;
  }
  for (index = 0; index < count; ++index)
    if (rows[index].value_atoms * 10000ULL > total)
      rows[kept++] = rows[index];
  qsort(rows, kept, sizeof *rows, q11_compare);
  for (index = 0; index < kept; ++index) {
    if (out != NULL && outlen > 0 && used + 48 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%s%d:%llu",
                               used == 0 ? "" : " ", rows[index].partkey,
                               rows[index].value_atoms);
  }
  free(rows);
}

/* TPC-H Q18: dense order build with three carried attributes and lineitem
 * quantity SUM; the formatter filters groups above 300.00 and keeps the top
 * 100 by totalprice descending, orderdate ascending (orderkey tie-break). */
typedef struct {
  int32_t custkey;
  int32_t orderkey;
  int32_t orderdate;
  int32_t totalprice_cents;
  unsigned long long qty_cents;
} q18_row;

static aigen_join_plan q18_plan(uint32_t capacity) {
  static const aigen_expr qty = {.kind = AIGEN_EXPR_COLUMN,
                                 .column = "l_quantity_cents"};
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_orderkey";
  plan.probe.key_column = "l_orderkey";
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &qty;
  plan.aggregate_count = 1;
  plan.carried_columns[0] = "o_custkey";
  plan.carried_columns[1] = "o_orderdate";
  plan.carried_columns[2] = "o_totalprice_cents";
  plan.carried_count = 3;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static int q18_better(const q18_row *left, const q18_row *right) {
  if (left->totalprice_cents != right->totalprice_cents)
    return left->totalprice_cents > right->totalprice_cents;
  if (left->orderdate != right->orderdate)
    return left->orderdate < right->orderdate;
  return left->orderkey < right->orderkey;
}

static void format_q18_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  q18_row top[100];
  size_t top_count = 0;
  size_t index;
  size_t used = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index) {
    q18_row row;
    size_t pos;
    if (groups[index].key == 0 || groups[index].count == 0)
      continue;
    row.qty_cents = (unsigned long long)(groups[index].sums[0] + 0.5);
    if (row.qty_cents <= 30000ULL)
      continue;
    row.orderkey = groups[index].key;
    row.custkey = groups[index].carried[0];
    row.orderdate = groups[index].carried[1];
    row.totalprice_cents = groups[index].carried[2];
    if (top_count < 100) {
      pos = top_count++;
    } else {
      if (!q18_better(&row, &top[99]))
        continue;
      pos = 99;
    }
    while (pos > 0 && q18_better(&row, &top[pos - 1])) {
      top[pos] = top[pos - 1];
      --pos;
    }
    top[pos] = row;
  }
  for (index = 0; index < top_count; ++index) {
    if (out != NULL && outlen > 0 && used + 64 < outlen)
      used += (size_t)snprintf(out + used, outlen - used,
                               "%s%d:%d:%d:%d:%llu", used == 0 ? "" : " ",
                               top[index].custkey, top[index].orderkey,
                               top[index].orderdate, top[index].totalprice_cents,
                               top[index].qty_cents);
  }
}

/* TPC-H Q7: France/Germany customer orders matched to France/Germany supplier
 * lineitems shipped 1995-1996; four precomputed revenue columns encode
 * supplier-country and ship-year atoms, folded by carried customer side. */
static aigen_join_plan q7_plan(uint32_t capacity) {
  static const aigen_expr fr95 = {.kind = AIGEN_EXPR_COLUMN,
                                  .column = "l_rev_fr_1995"};
  static const aigen_expr fr96 = {.kind = AIGEN_EXPR_COLUMN,
                                  .column = "l_rev_fr_1996"};
  static const aigen_expr de95 = {.kind = AIGEN_EXPR_COLUMN,
                                  .column = "l_rev_de_1995"};
  static const aigen_expr de96 = {.kind = AIGEN_EXPR_COLUMN,
                                  .column = "l_rev_de_1996"};
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_orderkey";
  plan.build.predicates[0].column = "o_cust_side";
  plan.build.predicates[0].op = AIGEN_CMP_GE;
  plan.build.predicates[0].value_int = 1;
  plan.build.predicate_count = 1;
  plan.probe.key_column = "l_orderkey";
  if (getenv("AIGEN_Q7_RAW_PRED") == NULL) {
    plan.probe.predicates[0].column = "l_q7_qualifies";
    plan.probe.predicates[0].op = AIGEN_CMP_EQ;
    plan.probe.predicates[0].value_int = 1;
    plan.probe.predicate_count = 1;
  } else {
    plan.probe.predicates[0].column = "l_shipdate";
    plan.probe.predicates[0].op = AIGEN_CMP_GE;
    plan.probe.predicates[0].value_int = 9131; /* 1995-01-01 */
    plan.probe.predicates[1].column = "l_shipdate";
    plan.probe.predicates[1].op = AIGEN_CMP_LT;
    plan.probe.predicates[1].value_int = 9862; /* 1997-01-01 */
    plan.probe.predicates[2].column = "l_supp_in_scope";
    plan.probe.predicates[2].op = AIGEN_CMP_EQ;
    plan.probe.predicates[2].value_int = 1;
    plan.probe.predicate_count = 3;
  }
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &fr95;
  plan.aggregates[1].kind = AIGEN_AGG_SUM;
  plan.aggregates[1].value = &fr96;
  plan.aggregates[2].kind = AIGEN_AGG_SUM;
  plan.aggregates[2].value = &de95;
  plan.aggregates[3].kind = AIGEN_AGG_SUM;
  plan.aggregates[3].value = &de96;
  plan.aggregate_count = 4;
  plan.carried_columns[0] = "o_cust_side";
  plan.carried_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q7_answer(const aigen_join_group *groups, size_t capacity,
                             char *out, size_t outlen) {
  unsigned long long fr95 = 0, fr96 = 0, de95 = 0, de96 = 0;
  size_t index;
  for (index = 0; index < capacity; ++index) {
    int side;
    if (groups[index].key == 0 || groups[index].count == 0)
      continue;
    side = groups[index].carried[0];
    if (side == 2) {
      fr95 += (unsigned long long)(groups[index].sums[0] + 0.5);
      fr96 += (unsigned long long)(groups[index].sums[1] + 0.5);
    } else if (side == 1) {
      de95 += (unsigned long long)(groups[index].sums[2] + 0.5);
      de96 += (unsigned long long)(groups[index].sums[3] + 0.5);
    }
  }
  if (out != NULL && outlen > 0)
    snprintf(out, outlen,
             "FRANCE:GERMANY:1995:%llu FRANCE:GERMANY:1996:%llu "
             "GERMANY:FRANCE:1995:%llu GERMANY:FRANCE:1996:%llu",
             fr95, fr96, de95, de96);
}

/* TPC-H Q5: Asia customer/supplier revenue. The composite join key
 * (orderkey * 32 + nationkey) makes the customer-nation = supplier-nation
 * condition an exact key equality, so sorted merge groups per (order, nation);
 * the formatter folds exact scale-10000 revenue atoms by the low 5-bit nation
 * code. Low build selectivity from ASIA + 1994 predicates selects the sparse
 * skip-block path through the existing admission rule. */
typedef struct {
  int32_t nation;
  unsigned long long atoms;
} q5_entry;

static int compare_q5_entries(const void *left, const void *right) {
  const q5_entry *a = left;
  const q5_entry *b = right;
  if (a->atoms != b->atoms)
    return a->atoms < b->atoms ? 1 : -1;
  if (a->nation != b->nation)
    return a->nation < b->nation ? -1 : 1;
  return 0;
}

static aigen_join_plan q5_plan(uint32_t capacity) {
  static const aigen_expr revenue = {.kind = AIGEN_EXPR_COLUMN,
                                     .column = "l_revenue_atoms"};
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "o_join_key";
  plan.build.predicates[0].column = "o_orderdate";
  plan.build.predicates[0].op = AIGEN_CMP_GE;
  plan.build.predicates[0].value_int = 8766; /* 1994-01-01 */
  plan.build.predicates[1].column = "o_orderdate";
  plan.build.predicates[1].op = AIGEN_CMP_LT;
  plan.build.predicates[1].value_int = 9131; /* 1995-01-01 */
  plan.build.predicates[2].column = "o_cust_asia";
  plan.build.predicates[2].op = AIGEN_CMP_EQ;
  plan.build.predicates[2].value_int = 1;
  plan.build.predicate_count = 3;
  plan.probe.key_column = "l_join_key";
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &revenue;
  plan.aggregate_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q5_answer(const aigen_join_group *groups, size_t capacity,
                             char *out, size_t outlen) {
  unsigned long long revenue[32] = {0};
  q5_entry entries[32];
  size_t count = 0;
  size_t index;
  size_t used = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index) {
    uint32_t nation;
    if (groups[index].key == 0 || groups[index].count == 0)
      continue;
    nation = (uint32_t)groups[index].key & 31u;
    if (nation >= 32u)
      continue;
    revenue[nation] += (unsigned long long)(groups[index].sums[0] + 0.5);
  }
  for (index = 0; index < 32; ++index)
    if (revenue[index] > 0) {
      entries[count].nation = (int32_t)index;
      entries[count].atoms = revenue[index];
      ++count;
    }
  qsort(entries, count, sizeof *entries, compare_q5_entries);
  for (index = 0; index < count; ++index) {
    if (out != NULL && outlen > 0 && used + 32 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%s%d:%llu",
                               index == 0 ? "" : " ", entries[index].nation,
                               entries[index].atoms);
  }
}

/* TPC-H Q13: every customer is a sorted-merge build group, so unmatched
 * customers emit dense groups with count 0 and the generic COUNT aggregate
 * reproduces the LEFT JOIN distribution; the formatter builds the c_count
 * histogram and sorts by custdist descending then c_count descending. */
typedef struct {
  int32_t c_count;
  unsigned long long custdist;
} q13_entry;

static int compare_q13_entries(const void *left, const void *right) {
  const q13_entry *a = left;
  const q13_entry *b = right;
  if (a->custdist != b->custdist)
    return a->custdist < b->custdist ? 1 : -1;
  if (a->c_count != b->c_count)
    return a->c_count < b->c_count ? 1 : -1;
  return 0;
}

static aigen_join_plan q13_plan(uint32_t capacity) {
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "c_custkey";
  plan.probe.key_column = "o_custkey";
  plan.probe.predicates[0].column = "o_qualifies";
  plan.probe.predicates[0].op = AIGEN_CMP_EQ;
  plan.probe.predicates[0].value_int = 1;
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_COUNT;
  plan.aggregate_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q13_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  uint32_t max_count = 0;
  unsigned long long *histogram;
  q13_entry *entries;
  size_t count = 0;
  size_t index;
  size_t used = 0;
  if (out != NULL && outlen > 0)
    out[0] = '\0';
  for (index = 0; index < capacity; ++index) {
    uint32_t value;
    if (groups[index].key == 0)
      continue;
    value = (uint32_t)groups[index].count;
    if (value > max_count)
      max_count = value;
  }
  histogram = calloc((size_t)max_count + 1, sizeof *histogram);
  entries = calloc((size_t)max_count + 1, sizeof *entries);
  if (histogram == NULL || entries == NULL) {
    free(histogram);
    free(entries);
    return;
  }
  for (index = 0; index < capacity; ++index) {
    if (groups[index].key == 0)
      continue;
    histogram[groups[index].count] += 1;
  }
  for (index = 0; index <= (size_t)max_count; ++index)
    if (histogram[index] > 0) {
      entries[count].c_count = (int32_t)index;
      entries[count].custdist = histogram[index];
      ++count;
    }
  qsort(entries, count, sizeof *entries, compare_q13_entries);
  for (index = 0; index < count; ++index) {
    if (out != NULL && outlen > 0 && used + 32 < outlen)
      used += (size_t)snprintf(out + used, outlen - used, "%s%d:%llu",
                               index == 0 ? "" : " ", entries[index].c_count,
                               entries[index].custdist);
  }
  free(histogram);
  free(entries);
}

/* TPC-H Q17: part build filtered to Brand#23/MED BOX; lineitem carries the
 * per-part 0.2*avg(quantity) threshold predicate flag and exact price cents.
 * The generic SUM kernel folds all qualifying groups into one cents total. */
static aigen_join_plan q17_plan(uint32_t capacity) {
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice_cents"};
  static aigen_join_plan plan;
  memset(&plan, 0, sizeof plan);
  plan.build.key_column = "p_partkey";
  plan.build.predicates[0].column = "p_q17_match";
  plan.build.predicates[0].op = AIGEN_CMP_EQ;
  plan.build.predicates[0].value_int = 1;
  plan.build.predicate_count = 1;
  plan.probe.key_column = "l_partkey";
  plan.probe.predicates[0].column = "l_q17_qualifies";
  plan.probe.predicates[0].op = AIGEN_CMP_EQ;
  plan.probe.predicates[0].value_int = 1;
  plan.probe.predicate_count = 1;
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &price;
  plan.aggregate_count = 1;
  plan.table_capacity = capacity;
  plan.phases = AIGEN_JOIN_PHASE_BOTH;
  plan.hoist_pointers = 1;
  return plan;
}

static void format_q17_answer(const aigen_join_group *groups, size_t capacity,
                              char *out, size_t outlen) {
  unsigned long long total = 0;
  size_t index;
  for (index = 0; index < capacity; ++index)
    if (groups[index].key != 0)
      total += (unsigned long long)(groups[index].sums[0] + 0.5);
  if (out != NULL && outlen > 0)
    snprintf(out, outlen, "%llu", total);
}

/* Declared in include/aigen_join.h: the semi-aware grid variant. */
int aigen_join_grid_semi(const aigen_join_plan *base_plan,
                         const aigen_join_layout *layout,
                         const aigen_dataset *build,
                         const aigen_dataset *probe,
                         const aigen_join_semi_phase *semi_phase,
                         uint32_t capacity, uint32_t rounds,
                         const char *receipt_path);

int main(int argc, char **argv) {
  const char *build_path = NULL;
  const char *probe_path = NULL;
  int repeats = 5;
  long long cutoff_days = -1;
  long long build_cutoff_days = -1;
  long long build_key_cutoff = -1;
  uint32_t capacity = 1u << 20;
  uint32_t bloom_bits = 1u << 23;
  int runtime_filter_choice = -1; /* -1 adaptive, 0 off, 1 forced on */
  const char *runtime_filter_policy = "adaptive";
  double runtime_filter_load = 0.0;
  double runtime_filter_reject = 0.0;
  double runtime_filter_score = 0.0;
  int prefetch_distance = 0;
  const char *customer_path = NULL;
  const char *customer_segment = "BUILDING";
  const char *query = "q3";
  const char *promo_arg = NULL;
  const char *q19_branch_arg = NULL;
  const char *q12_pass_arg = NULL;
  int q14_promo = 0;
  int q14_single = 1;
  int q19_branch = 0;
  int q12_pass = 0;

  aigen_dataset build;
  aigen_dataset probe;
  aigen_dataset customer;
  aigen_join_plan plan;
  aigen_join_layout layout;
  aigen_join_plan oracle_plan;
  aigen_join_group *groups;
  aigen_join_stats stats;
  aigen_join_group *copy;
  char err[512] = {0};
  static char answer[AIGEN_JOIN_ANSWER_BYTES];
  uint64_t digest = 0;
  uint64_t *samples;
  uint64_t *kernel_samples;
  uint64_t *semi_samples = NULL;
  uint64_t *total_samples = NULL;
  uint64_t semi_median_ns = 0;
  uint64_t total_median_ns = 0;
  uint64_t semi_key_count = 0;
  aigen_join_semi semi;
  aigen_predicate segment_predicate = {0};
  int have_customer = 0;
  uint64_t phase_build_ns = 0;
  uint64_t phase_probe_ns = 0;
  int run;
  /* Kernel arm: caller-owned table and the io view of it. */
  uint32_t *keys;
  double *sums;
  uint64_t *counts = NULL;
  uint32_t *counts32 = NULL;
  int32_t *carried;
  uint8_t *bloom;
  uint64_t filter_off_ns = 0;
  uint64_t runtime_filtered = 0;
  aigen_join_io io;
  int mismatched_groups = 0;
  aigen_autobench_hw hardware;
  aigen_autobench_workload workload;

  for (int index = 1; index < argc; ++index) {
    if (strcmp(argv[index], "--query") == 0 && index + 1 < argc)
      query = argv[++index];
    else if (strcmp(argv[index], "--promo") == 0 && index + 1 < argc)
      promo_arg = argv[++index];
    else if (strcmp(argv[index], "--q19-branch") == 0 && index + 1 < argc)
      q19_branch_arg = argv[++index];
    else if (strcmp(argv[index], "--q12-pass") == 0 && index + 1 < argc)
      q12_pass_arg = argv[++index];
    else if (strcmp(argv[index], "--capacity") == 0 && index + 1 < argc)
      capacity = (uint32_t)strtoul(argv[++index], NULL, 10);
    else if (strcmp(argv[index], "--bloom-bits") == 0 && index + 1 < argc)
      bloom_bits = (uint32_t)strtoul(argv[++index], NULL, 10);
    else if (strcmp(argv[index], "--runtime-filter") == 0)
      runtime_filter_choice = 1;
    else if (strcmp(argv[index], "--no-runtime-filter") == 0)
      runtime_filter_choice = 0;
    else if (strcmp(argv[index], "--prefetch-distance") == 0 && index + 1 < argc)
      prefetch_distance = atoi(argv[++index]);
    else if (strcmp(argv[index], "--cutoff-days") == 0 && index + 1 < argc) {
      /* Sweep the probe predicate's selectivity without touching the code, so the
       * scan cost and the table cost can be separated. */
      cutoff_days = atoll(argv[++index]);
    }
    else if (strcmp(argv[index], "--build-cutoff-days") == 0 && index + 1 < argc) {
      /* Sweep build cardinality while holding the probe scan fixed. */
      build_cutoff_days = atoll(argv[++index]);
    }
    else if (strcmp(argv[index], "--build-key-cutoff") == 0 && index + 1 < argc) {
      /* Clustered build keys: predicate on the join key itself, so granule
       * pruning of the sorted probe has a non-trivial key range to work with. */
      build_key_cutoff = atoll(argv[++index]);
    }
    else if (strcmp(argv[index], "--repeats") == 0 && index + 1 < argc)
      repeats = atoi(argv[++index]);
    else if (strcmp(argv[index], "--customer") == 0 && index + 1 < argc)
      customer_path = argv[++index];
    else if (strcmp(argv[index], "--customer-segment") == 0 && index + 1 < argc)
      customer_segment = argv[++index];
    else if (build_path == NULL)
      build_path = argv[index];
    else if (probe_path == NULL)
      probe_path = argv[index];
    else {
      fprintf(stderr, "unexpected argument: %s\n", argv[index]);
      return 2;
    }
  }
  if (build_path == NULL || probe_path == NULL) {
    fprintf(stderr,
            "usage: aigen_join_bench <build.aigen> <probe.aigen> "
            "[--query q2|q3|q4|q5|q7|q8|q9|q10|q11|q12|q13|q14|q15|q16|q17|q18|q19|q20|q21|q22] [--promo 0|1] "
            "[--q19-branch 0|1|2|3] [--q12-pass 0|1|2] [--capacity N] "
            "[--repeats N] [--customer <customer.aigen>]\n");
    return 2;
  }
  if (strcmp(query, "q3") != 0 && strcmp(query, "q4") != 0 &&
      strcmp(query, "q5") != 0 && strcmp(query, "q7") != 0 &&
      strcmp(query, "q8") != 0 &&
      strcmp(query, "q10") != 0 && strcmp(query, "q11") != 0 &&
      strcmp(query, "q12") != 0 && strcmp(query, "q13") != 0 &&
      strcmp(query, "q14") != 0 && strcmp(query, "q15") != 0 &&
      strcmp(query, "q17") != 0 && strcmp(query, "q18") != 0 &&
      strcmp(query, "q19") != 0 && strcmp(query, "q22") != 0 &&
      strcmp(query, "q2") != 0 &&
      strcmp(query, "q9") != 0 && strcmp(query, "q16") != 0 &&
      strcmp(query, "q20") != 0 && strcmp(query, "q21") != 0) {
    fprintf(stderr, "unsupported query: %s\n", query);
    return 2;
  }
  if (strcmp(query, "q12") == 0) {
    if (q12_pass_arg != NULL)
      q12_pass = atoi(q12_pass_arg);
    else
      q12_pass = 0;
    if (q12_pass < 0 || q12_pass > 2) {
      fprintf(stderr, "q12 requires --q12-pass 0|1|2\n");
      return 2;
    }
  } else if (q12_pass_arg != NULL) {
    fprintf(stderr, "--q12-pass is only defined for q12\n");
    return 2;
  }
  if (strcmp(query, "q19") == 0) {
    if (q19_branch_arg != NULL)
      q19_branch = atoi(q19_branch_arg);
    if (q19_branch < 0 || q19_branch > 3) {
      fprintf(stderr,
              "q19 requires --q19-branch 0|1|2|3 (0=combined single pass)\n");
      return 2;
    }
  } else if (q19_branch_arg != NULL) {
    fprintf(stderr, "--q19-branch is only defined for q19\n");
    return 2;
  }
  if (strcmp(query, "q14") == 0) {
    if (promo_arg != NULL) {
      if (strcmp(promo_arg, "0") != 0 && strcmp(promo_arg, "1") != 0) {
        fprintf(stderr, "q14 --promo must be 0|1 (legacy two-pass mode)\n");
        return 2;
      }
      q14_promo = promo_arg[0] - '0';
      q14_single = 0;
    }
  } else if (promo_arg != NULL) {
    fprintf(stderr, "--promo is only defined for q14\n");
    return 2;
  }
  if ((strcmp(query, "q4") == 0 || strcmp(query, "q5") == 0 ||
       strcmp(query, "q7") == 0 || strcmp(query, "q8") == 0 ||
       strcmp(query, "q10") == 0 ||
       strcmp(query, "q11") == 0 || strcmp(query, "q12") == 0 ||
       strcmp(query, "q13") == 0 || strcmp(query, "q14") == 0 ||
       strcmp(query, "q15") == 0 ||
       strcmp(query, "q18") == 0 || strcmp(query, "q19") == 0 ||
       strcmp(query, "q22") == 0 || strcmp(query, "q9") == 0 ||
       strcmp(query, "q16") == 0 || strcmp(query, "q20") == 0 ||
       strcmp(query, "q21") == 0 || strcmp(query, "q2") == 0) &&
      customer_path != NULL) {
    fprintf(stderr, "customer semi-join is only defined for q3\n");
    return 2;
  }
  memset(&customer, 0, sizeof customer);
  memset(&semi, 0, sizeof semi);

  if (aigen_dataset_open(build_path, &build, err, sizeof err) != AIGEN_OK ||
      aigen_dataset_open(probe_path, &probe, err, sizeof err) != AIGEN_OK) {
    fprintf(stderr, "dataset: %s\n", err);
    return 1;
  }
  if (strcmp(query, "q2") == 0)
    plan = q2_plan(capacity);
  else if (strcmp(query, "q4") == 0)
    plan = q4_plan(capacity);
  else if (strcmp(query, "q14") == 0)
    plan = q14_single ? q14_single_plan(capacity)
                      : q14_plan(capacity, q14_promo);
  else if (strcmp(query, "q15") == 0)
    plan = q15_plan(capacity);
  else if (strcmp(query, "q11") == 0)
    plan = q11_plan(capacity);
  else if (strcmp(query, "q10") == 0)
    plan = q10_plan(capacity);
  else if (strcmp(query, "q8") == 0)
    plan = q8_plan(capacity);
  else if (strcmp(query, "q7") == 0)
    plan = q7_plan(capacity);
  else if (strcmp(query, "q5") == 0)
    plan = q5_plan(capacity);
  else if (strcmp(query, "q13") == 0)
    plan = q13_plan(capacity);
  else if (strcmp(query, "q17") == 0)
    plan = q17_plan(capacity);
  else if (strcmp(query, "q18") == 0)
    plan = q18_plan(capacity);
  else if (strcmp(query, "q12") == 0)
    plan = q12_plan(capacity, q12_pass);
  else if (strcmp(query, "q19") == 0)
    plan = q19_branch == 0 ? q19_single_plan(capacity)
                           : q19_plan(capacity, q19_branch);
  else if (strcmp(query, "q22") == 0)
    plan = q22_plan(capacity);
  else if (strcmp(query, "q9") == 0)
    plan = q9_plan(capacity);
  else if (strcmp(query, "q16") == 0)
    plan = q16_plan(capacity);
  else if (strcmp(query, "q20") == 0)
    plan = q20_plan(capacity);
  else if (strcmp(query, "q21") == 0)
    plan = q21_plan(capacity);
  else
    plan = q3_plan(capacity);
  plan.bloom_bits = bloom_bits;
  plan.runtime_filter = runtime_filter_choice == 1 ? 1 : 0;
  plan.prefetch_distance = prefetch_distance;
  plan.partition_count = 1;
  /* Resource-friendly default layout: pack only the plan's aggregates into
   * the probe stride, and use 32-bit counts when the whole probe fits. The
   * legacy layout remains selectable for ablation. */
  plan.compact_sums = (uint32_t)plan.aggregate_count;
  plan.compact_counts = probe.rows <= UINT32_MAX;
  if (getenv("AIGEN_JOIN_LEGACY_LAYOUT") != NULL) {
    plan.compact_sums = 0;
    plan.compact_counts = 0;
  }
  if (customer_path != NULL) {
    if (customer_segment == NULL || customer_segment[0] == '\0') {
      fprintf(stderr, "customer segment must be a non-empty string\n");
      return 2;
    }
    if (aigen_dataset_open(customer_path, &customer, err, sizeof err) !=
        AIGEN_OK) {
      fprintf(stderr, "customer dataset: %s\n", err);
      return 1;
    }
    have_customer = 1;
    segment_predicate.column = "c_mktsegment";
    segment_predicate.op = AIGEN_CMP_EQ;
    segment_predicate.value_int = (unsigned char)customer_segment[0];
    if (aigen_join_semi_prepare(&customer, "c_custkey", &segment_predicate, 1,
                                &semi, err, sizeof err) != AIGEN_OK) {
      fprintf(stderr, "semi join: %s\n", err);
      aigen_dataset_close(&customer);
      aigen_dataset_close(&build);
      aigen_dataset_close(&probe);
      return 1;
    }
    plan.semi_filter = 1;
    plan.semi_key_column = "o_custkey";
  }
  if (strcmp(query, "q3") == 0) {
    if (cutoff_days >= 0)
      plan.probe.predicates[0].value_int = cutoff_days;
    if (build_cutoff_days >= 0 && plan.build.predicate_count > 0)
      plan.build.predicates[0].value_int = build_cutoff_days;
    if (build_key_cutoff >= 0 && plan.build.predicate_count > 0) {
      plan.build.predicates[0].column = "o_orderkey";
      plan.build.predicates[0].op = AIGEN_CMP_LT;
      plan.build.predicates[0].value_int = build_key_cutoff;
    }
  }
  /* Diagnostic hook: measure the build phase with sequential slots to see the
   * ceiling for a build-layout change (radix partitioning). Wrong results, so it is
   * never part of a receipt's answer. */
  if (getenv("AIGEN_BUILD_SEQ") != NULL)
    plan.build_seq_slots = 1;
  /* Radix-ordered build: bucket the build rows by slot so the inserts walk the table
   * in ascending order. The ordering itself is timed and reported separately, since
   * it is work we would have to pay for too. */
  if (getenv("AIGEN_RADIX_BUILD") != NULL)
    plan.radix_build = 1;
  /* Slot = key & mask: sequential build when the build side is sorted by key. */
  if (getenv("AIGEN_LOW_HASH") != NULL)
    plan.low_hash = 1;
  if (getenv("AIGEN_GRANULE") != NULL)
    plan.granule_filter = 1;
  if (getenv("AIGEN_DEFER_GROUP_ACCUM") != NULL)
    plan.defer_group_accum = 1;
  /* Ordered-input admission: if the key columns are ordered and the passing
   * build side fits the table, the dense sorted merge replaces the hash table.
   * Anything that fails admission falls back to the plain hash plan. */
  if (getenv("AIGEN_JOIN_HASH") == NULL) {
    aigen_join_plan ordered = plan;
    ordered.sorted_merge = 1;
    ordered.merge_clean = 1;
    ordered.build_mask = plan.build.predicate_count > 0 ? 1 : 0;
    ordered.build_mask_fast = ordered.build_mask;
    if (plan.semi_filter) {
      /* Full-Q3 sweep (feedback 0092): with the semi filter reducing build
       * groups and pass rows, the simple buildmask-fast sorted merge beats the
       * two-table match/skip/native/blockpass pipeline at both scales and
       * thread counts. The straight-line semi mask vector path then wins
       * another 3.2-4.5% over the scalar build mask (feedback 0093). The mask
       * matrix sweep (feedback 0095) shows match_mask helps single-thread full
       * Q3 by 3.3-3.6% but costs 1.4-1.7% at four threads, so only the
       * single-thread admission enables it; skip_mask variants lose badly.
       * The sorted-merge skip block (feedback 0097) tests the last key of an
       * 8-row block on the sorted probe before the scalar skip, cutting 5-6%
       * at one thread and making match_mask pay at four threads too. The
       * runtime-dispatched SIMD semi membership helper (feedback 0098) then
       * cuts full Q3 another 13-16% by gathering the dense bitset 8 words at a
       * time; the branchless binary tail inside a stopped skip block (feedback
       * 0099) removes the last scalar skip exit branch; prefetching the probe
       * predicate columns at the stopped skip block (feedback 0100) hides their
       * latency before match at one thread while four threads stay unprefetched.
       * Keep the two-table promotion untouched. */
      ordered.build_mask_vec = ordered.build_mask;
      ordered.semi_filter_vec = 1;
      ordered.match_mask = 1;
      ordered.skip_mask = 0;
      ordered.probe_skip_block = 8;
      ordered.probe_skip_binary = 1;
      ordered.match_prefetch = 1;
      ordered.native_target = 0;
      ordered.wide_skip = 0;
      ordered.fused_skip_match = 0;
      ordered.block_pass_buffer = 0;
    } else {
      uint64_t passing_build = build.rows;
      int low_build_selectivity = 0;
      int small_sorted_closure = 0;
      aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err);
      if (aigen_join_count_build_passing(&plan, &build, &layout,
                                         &passing_build) == AIGEN_OK &&
          build.rows != 0 && passing_build * 2 <= build.rows)
        low_build_selectivity = 1;
      /* Tiny predicate-free sorted-merge closures (pre-closed presence,
       * argmin and threshold joins) pay more for wide skip/match masks than
       * for a two-row probe skip block with binary tail at cold dispatch. */
      small_sorted_closure =
          !plan.semi_filter && layout.build_predicate_count == 0 &&
          layout.probe_predicate_count == 0 && build.rows != 0 &&
          build.rows <= 1024 && probe.rows <= 8192;
      if (small_sorted_closure)
        low_build_selectivity = 1;
      if (getenv("AIGEN_JOIN_FUSED") != NULL)
        low_build_selectivity = 0;
      if (getenv("AIGEN_SKIP_BLOCK") != NULL)
        low_build_selectivity = 1;
      ordered.build_mask_vec = ordered.build_mask;
      if (low_build_selectivity) {
        /* Low build selectivity: stopped skip blocks with a branchless binary
         * tail and predicate prefetch beat the fused skip/match mask path.
         * Scalar-only probes with one or two predicates prefer a 16-row block
         * compiled for the host target; scalar probes with three or more
         * predicates (Q19's four bounds/equality guards) and RHS column
         * predicates prefer block 32, with generic code only for RHS. */
        const char *block_env = getenv("AIGEN_SKIP_BLOCK_N");
        int has_rhs_predicate = 0;
        size_t predicate_index;
        for (predicate_index = 0;
             predicate_index < layout.probe_predicate_count; ++predicate_index)
          if (layout.probe_predicate_rhs[predicate_index] != NULL)
            has_rhs_predicate = 1;
        ordered.match_mask = small_sorted_closure ? 0 : 1;
        ordered.skip_mask = 0;
        ordered.probe_skip_block =
            block_env != NULL
                ? atoi(block_env)
                : (small_sorted_closure
                       ? 2
                       : ((has_rhs_predicate ||
                           layout.probe_predicate_count >= 3)
                              ? 32
                              : 16));
        ordered.probe_skip_binary = 1;
        ordered.match_prefetch = getenv("AIGEN_NO_PREFETCH") == NULL ? 1 : 0;
        ordered.native_target =
            has_rhs_predicate
                ? (getenv("AIGEN_SKIP_NATIVE") != NULL ? 1 : 0)
                : (getenv("AIGEN_SKIP_NATIVE") != NULL ? 0 : 1);
        ordered.wide_skip = 0;
        ordered.fused_skip_match = 0;
        ordered.block_pass_buffer = 0;
      } else {
        ordered.match_mask = 1;
        ordered.skip_mask = 1;
        ordered.native_target = 1;
        ordered.wide_skip = 1;
        ordered.fused_skip_match = 1;
        ordered.block_pass_buffer =
            ordered.fused_skip_match && ordered.build_mask &&
            ordered.build_mask_fast;
      }
    }
    if (aigen_join_validate(&ordered, &build, &probe, &layout, err,
                            sizeof err) != AIGEN_OK) {
      ordered.match_mask = 0;
      ordered.fused_skip_match = 0;
      ordered.block_pass_buffer = 0;
      if (aigen_join_validate(&ordered, &build, &probe, &layout, err,
                              sizeof err) != AIGEN_OK) {
        ordered.merge_clean = 0;
        ordered.build_mask = 0;
        ordered.build_mask_fast = 0;
        ordered.build_mask_vec = 0;
        ordered.block_pass_buffer = 0;
        if (aigen_join_validate(&ordered, &build, &probe, &layout, err,
                                sizeof err) != AIGEN_OK)
          ordered.sorted_merge = 0;
      }
    }
    if (ordered.sorted_merge)
      plan = ordered;
  }
  if (aigen_join_validate(&plan, &build, &probe, &layout, err, sizeof err) !=
      AIGEN_OK) {
    fprintf(stderr, "plan: %s\n", err);
    aigen_dataset_close(&build);
    aigen_dataset_close(&probe);
    return 1;
  }

  fprintf(stderr, "join: capacity=%u, harness bytes~%zu MB\n", capacity,
          byte_budget(capacity) / (1024 * 1024));
  if (getenv("JOIN_GRID_RECEIPT") != NULL) {
    aigen_join_semi_phase phase;
    memset(&phase, 0, sizeof phase);
    if (plan.semi_filter) {
      phase.inner = &customer;
      phase.key_column = "c_custkey";
      phase.predicates = &segment_predicate;
      phase.predicate_count = 1;
      phase.semi = &semi;
    }
    int status = aigen_join_grid_semi(
        &plan, &layout, &build, &probe, plan.semi_filter ? &phase : NULL,
        capacity, 9, getenv("JOIN_GRID_RECEIPT"));
    if (have_customer) {
      aigen_join_semi_release(&semi);
      aigen_dataset_close(&customer);
    }
    aigen_dataset_close(&build);
    aigen_dataset_close(&probe);
    return status;
  }

  groups = calloc(capacity, sizeof *groups);
  copy = calloc(capacity, sizeof *copy);
  samples = calloc((size_t)repeats, sizeof *samples);
  kernel_samples = calloc((size_t)repeats, sizeof *kernel_samples);
  if (plan.semi_filter) {
    semi_samples = calloc((size_t)repeats, sizeof *semi_samples);
    total_samples = calloc((size_t)repeats, sizeof *total_samples);
  }
  keys = calloc(capacity, sizeof *keys);
  sums = calloc((size_t)capacity * aigen_join_sums_stride(&plan), sizeof *sums);
  if (plan.compact_counts)
    counts32 = calloc(capacity, sizeof *counts32);
  else
    counts = calloc(capacity, sizeof *counts);
  carried = calloc((size_t)capacity * AIGEN_JOIN_MAX_CARRIED, sizeof *carried);
  bloom = calloc((size_t)plan.bloom_bits / 8, 1);
  if (groups == NULL || copy == NULL || samples == NULL ||
      kernel_samples == NULL || keys == NULL ||
      sums == NULL || (plan.compact_counts ? counts32 == NULL : counts == NULL) ||
      carried == NULL || bloom == NULL ||
      (plan.semi_filter && (semi_samples == NULL || total_samples == NULL))) {
    fprintf(stderr, "out of memory (capacity %u needs %zu bytes)\n", capacity,
            (size_t)capacity * (sizeof *groups + sizeof *copy));
    return 1;
  }

  /* The oracle is never partitioned: one table, full capacity, every key. */
  oracle_plan = plan;
  oracle_plan.table_capacity = capacity;
  oracle_plan.partition_count = 1;
  if (aigen_join_reference_semi(&oracle_plan, &build, &probe,
                                plan.semi_filter ? &semi : NULL, groups, &stats,
                                err, sizeof err) != AIGEN_OK) {
    fprintf(stderr, "reference: %s\n", err);
    return 1;
  }
  /* Deferred group accumulation only pays when matches amortize the
   * per-group write-back. Mask/match pipelines already have their own block
   * loops; reserve the flag for dense scalar and fused-run shapes. */
  if (plan.sorted_merge && !plan.block_pass_buffer && stats.groups != 0 &&
      stats.joined_rows > stats.groups &&
      (!plan.build_mask || !plan.match_mask))
    plan.defer_group_accum = 1;
  /* Adaptive runtime-filter policy: a bloom over build keys competes with the
   * table probes it removes. Measure the build fill and the estimated probe
   * rejection from the admitted inputs before compiling the kernel: enable the
   * filter only when their product clears the calibrated 0.23 threshold. */
  runtime_filter_load =
      capacity != 0 ? (double)stats.build_attempts / (double)capacity : 0.0;
  runtime_filter_reject =
      build.rows != 0
          ? 1.0 - (double)stats.build_attempts / (double)build.rows
          : 0.0;
  runtime_filter_score = runtime_filter_load * runtime_filter_reject;
  if (plan.sorted_merge) {
    plan.runtime_filter = 0;
    runtime_filter_policy = "not-applicable-sorted-merge";
  } else if (runtime_filter_choice < 0) {
    plan.runtime_filter =
        runtime_filter_score >= AIGEN_RUNTIME_FILTER_MIN_SCORE ? 1 : 0;
    runtime_filter_policy = "adaptive";
  } else {
    runtime_filter_policy = runtime_filter_choice > 0 ? "forced-on" : "forced-off";
  }
  /* Theory admission: when the filter is on and the build key domain fits the
   * allocated bloom bits, the dense static bitmap is exact and cheaper than a
   * probabilistic bloom. Otherwise the existing bloom path remains. */
  if (plan.runtime_filter && !plan.sorted_merge) {
    aigen_join_plan bitmap = plan;
    bitmap.bitmap_filter = 1;
    bitmap.blocked_bloom = 0;
    if (aigen_join_validate(&bitmap, &build, &probe, &layout, err,
                            sizeof err) == AIGEN_OK)
      plan = bitmap;
  }
  memcpy(copy, groups, capacity * sizeof *copy);
  digest = aigen_join_top_digest(copy, capacity, 10, answer, sizeof answer);
  if (strcmp(query, "q2") == 0)
    format_q2_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q4") == 0)
    format_q4_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q10") == 0)
    format_q10_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q8") == 0)
    format_q8_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q7") == 0)
    format_q7_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q5") == 0)
    format_q5_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q13") == 0)
    format_q13_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q17") == 0)
    format_q17_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q18") == 0)
    format_q18_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q12") == 0)
    format_q12_answer(groups, capacity, answer, sizeof answer, q12_pass == 0);
  else if (strcmp(query, "q14") == 0)
    format_q14_answer(groups, capacity, answer, sizeof answer, q14_single);
  else if (strcmp(query, "q15") == 0)
    format_q15_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q11") == 0)
    format_q11_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q19") == 0)
    format_q19_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q22") == 0)
    format_q22_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q9") == 0)
    format_q9_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q16") == 0)
    format_q16_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q20") == 0)
    format_q20_answer(groups, capacity, answer, sizeof answer);
  else if (strcmp(query, "q21") == 0)
    format_q21_answer(groups, capacity, answer, sizeof answer);
  fprintf(stderr, "reference answer: %s\n", answer);
  fprintf(stderr, "reference digest: %016llx\n", (unsigned long long)digest);
  fprintf(stderr, "filter: plan.runtime_filter=%d bloom_bits=%u filtered=%llu\n",
          plan.runtime_filter, plan.bloom_bits,
          (unsigned long long)stats.runtime_filtered);

  /* Reference timing first, so the JSON below reports both arms of the same run. */
  for (run = 0; run < repeats; ++run) {
    const uint64_t start = now_ns();
    if (plan.semi_filter &&
        aigen_join_semi_fill(&customer, "c_custkey", &segment_predicate, 1,
                             &semi, err, sizeof err) != AIGEN_OK) {
      fprintf(stderr, "semi join: %s\n", err);
      return 1;
    }
    memset(groups, 0, capacity * sizeof *groups);
    aigen_join_reference_semi(&oracle_plan, &build, &probe,
                              plan.semi_filter ? &semi : NULL, groups, &stats,
                              err, sizeof err);
    samples[run] = now_ns() - start;
  }
  qsort(samples, (size_t)repeats, sizeof *samples, cmp_u64);

  /* Kernel arm: compile the plan, run it, compare group by group. */
  {
    jitkit_config config;
    jitkit_engine *engine = NULL;
    LLVMContextRef context;
    LLVMModuleRef module;
    const char *generator_problem = NULL;
    void *entry = NULL;
    void (*kernel)(aigen_join_io *) = NULL;
    uint64_t kernel_digest = 0;
    static char kernel_answer[AIGEN_JOIN_ANSWER_BYTES];
    jitkit_ledger ledger = {0};

    /* Bucketed build side: materialise key + build predicate + carried columns in
     * bucket order, so the kernel's inserts walk each bucket's ~16K-slot span
     * instead of jumping across the whole table. The scatter cost is reported as
     * partition_ns, because we would have to pay it too. */
    int32_t *part_keys = NULL;
    int32_t *part_predicate = NULL;
    int32_t *part_carried = NULL;
    uint64_t partition_ns = 0;
    if (getenv("AIGEN_BUILD_PARTITION") != NULL && build.rows > 0) {
      const uint64_t partition_start = now_ns();
      const uint32_t buckets = 64;
      const uint32_t mask = plan.table_capacity - 1;
      const int32_t *keys = aigen_column_bytes(&build, layout.build_key);
      const int32_t *predicate = layout.build_predicate_count > 0
                                     ? aigen_column_bytes(
                                           &build, layout.build_predicates[0])
                                     : NULL;
      const uint32_t carried_count = (uint32_t)layout.carried_count;
      /* Hoist the column pointers: looking them up per row made the scatter ~4x
       * more expensive than the streams it copies. */
      const int32_t *carried_source[AIGEN_JOIN_MAX_CARRIED];
      uint32_t column;
      for (column = 0; column < carried_count; ++column)
        carried_source[column] = aigen_column_bytes(&build, layout.carried[column]);
      uint32_t *counts_by_bucket = calloc(buckets + 1, sizeof *counts_by_bucket);
      uint32_t *cursor = calloc(buckets, sizeof *cursor);
      part_keys = calloc(build.rows, sizeof *part_keys);
      part_predicate = predicate != NULL
                           ? calloc(build.rows, sizeof *part_predicate)
                           : NULL;
      /* Column-major, like the file: io.carried_columns wants one pointer per
       * column, not interleaved rows. */
      part_carried = carried_count > 0
                         ? calloc((size_t)build.rows * carried_count,
                                  sizeof *part_carried)
                         : NULL;
      if (counts_by_bucket != NULL && cursor != NULL && part_keys != NULL &&
          (predicate == NULL || part_predicate != NULL) &&
          (carried_count == 0 || part_carried != NULL)) {
        uint64_t row;
        uint32_t bucket;
        for (row = 0; row < build.rows; ++row) {
          const uint64_t slot =
              ((uint64_t)(uint32_t)keys[row] * AIGEN_JOIN_HASH_MULT) & mask;
          counts_by_bucket[(slot >> 14) & (buckets - 1)] += 1;
        }
        for (bucket = 1; bucket <= buckets; ++bucket)
          counts_by_bucket[bucket] += counts_by_bucket[bucket - 1];
        for (row = 0; row < build.rows; ++row) {
          const uint64_t slot =
              ((uint64_t)(uint32_t)keys[row] * AIGEN_JOIN_HASH_MULT) & mask;
          const uint32_t owner = (uint32_t)((slot >> 14) & (buckets - 1));
          const uint32_t position =
              (owner == 0 ? 0 : counts_by_bucket[owner - 1]) + cursor[owner]++;
          uint32_t column;
          part_keys[position] = keys[row];
          if (predicate != NULL)
            part_predicate[position] = predicate[row];
          for (column = 0; column < carried_count; ++column)
            part_carried[(size_t)column * (size_t)build.rows + position] =
                carried_source[column][row];
        }
      } else {
        free(part_keys);
        free(part_predicate);
        free(part_carried);
        part_keys = NULL;
        part_predicate = NULL;
        part_carried = NULL;
      }
      /* Steady-state fill cost: the first fill pays the page faults for ~24 MB of
       * scratch, and a real run would pay those once too, but the per-run cost is
       * what decides whether the scatter can pay for itself. Refill twice more and
       * report the median of those. */
      if (part_keys != NULL) {
        uint64_t refills[2];
        int refill;
        for (refill = 0; refill < 2; ++refill) {
          const uint64_t refill_start = now_ns();
          uint64_t row;
          uint32_t bucket;
          /* Recount from zero: the first fill already prefix-summed this array,
           * and adding to it again would hand out positions past the scratch. */
          memset(counts_by_bucket, 0, (buckets + 1) * sizeof *counts_by_bucket);
          for (bucket = 0; bucket < buckets; ++bucket)
            cursor[bucket] = 0;
          for (row = 0; row < build.rows; ++row) {
            const uint64_t slot =
                ((uint64_t)(uint32_t)keys[row] * AIGEN_JOIN_HASH_MULT) & mask;
            counts_by_bucket[(slot >> 14) & (buckets - 1)] += 1;
          }
          for (bucket = 1; bucket <= buckets; ++bucket)
            counts_by_bucket[bucket] += counts_by_bucket[bucket - 1];
          for (row = 0; row < build.rows; ++row) {
            const uint64_t slot =
                ((uint64_t)(uint32_t)keys[row] * AIGEN_JOIN_HASH_MULT) & mask;
            const uint32_t owner = (uint32_t)((slot >> 14) & (buckets - 1));
            const uint32_t position =
                (owner == 0 ? 0 : counts_by_bucket[owner - 1]) + cursor[owner]++;
            uint32_t column;
            part_keys[position] = keys[row];
            if (predicate != NULL)
              part_predicate[position] = predicate[row];
            for (column = 0; column < carried_count; ++column)
              part_carried[(size_t)column * (size_t)build.rows + position] =
                  carried_source[column][row];
          }
          refills[refill] = now_ns() - refill_start;
        }
        partition_ns = refills[0] < refills[1] ? refills[0] : refills[1];
      }
      free(counts_by_bucket);
      free(cursor);
      if (partition_ns == 0)
        partition_ns = now_ns() - partition_start;
    }

    memset(&io, 0, sizeof io);
    /* Radix order: 256 buckets over the table, filled by counting sort on the
     * slot's high bits. The permutation is built once and its cost is reported, so
     * the build phase comparison is not hiding it. */
    int32_t *build_order = NULL;
    uint64_t order_ns = 0;
    if (plan.radix_build) {
      const uint64_t order_start = now_ns();
      const uint32_t buckets = 256;
      const uint32_t mask = plan.table_capacity - 1;
      uint32_t *counts_by_bucket = calloc(buckets + 1, sizeof *counts_by_bucket);
      build_order = calloc(build.rows, sizeof *build_order);
      if (counts_by_bucket == NULL || build_order == NULL) {
        free(counts_by_bucket);
        free(build_order);
        build_order = NULL;
        plan.radix_build = 0;
      } else {
        const int32_t *keys = aigen_column_bytes(&build, layout.build_key);
        uint32_t *cursor;
        uint64_t row;
        for (row = 0; row < build.rows; ++row) {
          const uint64_t key = (uint64_t)(uint32_t)keys[row];
          const uint64_t slot = (key * 2654435761u) & mask;
          counts_by_bucket[(slot >> 20) & (buckets - 1)] += 1;
        }
        for (row = 1; row <= buckets; ++row)
          counts_by_bucket[row] += counts_by_bucket[row - 1];
        cursor = calloc(buckets, sizeof *cursor);
        if (cursor != NULL) {
          for (row = 0; row < build.rows; ++row) {
            const uint64_t key = (uint64_t)(uint32_t)keys[row];
            const uint64_t slot = (key * 2654435761u) & mask;
            const uint32_t bucket = (uint32_t)((slot >> 20) & (buckets - 1));
            const uint32_t position =
                bucket == 0 ? cursor[0]++ : counts_by_bucket[bucket - 1] +
                                                cursor[bucket]++;
            build_order[position] = (int32_t)row;
          }
          free(cursor);
        } else {
          free(build_order);
          build_order = NULL;
          plan.radix_build = 0;
        }
        free(counts_by_bucket);
      }
      order_ns = now_ns() - order_start;
    }
    io.build_order = build_order;
    io.build_rows = (int64_t)build.rows;
    io.probe_rows = (int64_t)probe.rows;
    io.build_key = aigen_column_bytes(&build, layout.build_key);
    io.probe_key = aigen_column_bytes(&probe, layout.probe_key);
    io.table_capacity = capacity;
    io.run_build = 1;
    io.run_probe = 1;
    io.bloom = bloom;
    io.bloom_bits = plan.bloom_bits;
    io.runtime_filter = plan.runtime_filter;
    io.keys = keys;
    io.sums = sums;
    io.counts = plan.compact_counts ? NULL : counts;
    io.counts32 = plan.compact_counts ? counts32 : NULL;
    io.carried = carried;
    if (part_keys != NULL)
      io.build_key = part_keys;
    for (size_t index = 0; index < layout.build_predicate_count; ++index) {
      io.build_predicate_columns[index] =
          part_predicate != NULL && index == 0
              ? part_predicate
              : aigen_column_bytes(&build, layout.build_predicates[index]);
      if (layout.build_predicate_rhs[index] != NULL)
        io.build_predicate_rhs_columns[index] =
            aigen_column_bytes(&build, layout.build_predicate_rhs[index]);
    }
    for (size_t index = 0; index < layout.probe_predicate_count; ++index) {
      io.probe_predicate_columns[index] =
          aigen_column_bytes(&probe, layout.probe_predicates[index]);
      if (layout.probe_predicate_rhs[index] != NULL)
        io.probe_predicate_rhs_columns[index] =
            aigen_column_bytes(&probe, layout.probe_predicate_rhs[index]);
    }
    for (size_t index = 0; index < layout.carried_count; ++index)
      io.carried_columns[index] =
          part_carried != NULL
              ? part_carried + (size_t)index * (size_t)build.rows
              : aigen_column_bytes(&build, layout.carried[index]);
    for (size_t index = 0; index < layout.probe_column_count; ++index)
      io.probe_columns[index] =
          aigen_column_bytes(&probe, layout.probe_columns[index]);
    if (plan.semi_filter) {
      io.semi_key = aigen_column_bytes(&build, layout.semi_key);
      io.semi_bits = semi.bits;
      io.semi_key_min = semi.key_min;
      io.semi_key_count = semi.key_count;
    }

    memset(&config, 0, sizeof config);
    config.max_object_bytes = 4u << 20;
    config.opt_level = 3;
    if (plan.native_target) {
      jitkit_target_info host;
      if (jitkit_target_host(&host, err, sizeof err) != JITKIT_OK) {
        fprintf(stderr, "jitkit_target_host: %s\n", err);
        return 1;
      }
      config.cpu = host.cpu;
      config.features = host.features;
    }
    if (jitkit_create(&config, &engine, err, sizeof err) != JITKIT_OK) {
      fprintf(stderr, "jitkit_create: %s\n", err);
      return 1;
    }
    publish_runtime_symbols(engine, err, sizeof err);
    context = LLVMContextCreate();
    module = aigen_join_codegen_build(&plan, &layout, context,
                                      &generator_problem);
    if (module == NULL) {
      fprintf(stderr, "join codegen: %s\n",
              generator_problem != NULL ? generator_problem : "unknown");
      return 1;
    }
    if (getenv("AIGEN_DUMP_IR") != NULL) {
      char *text = LLVMPrintModuleToString(module);
      fprintf(stderr, "%s\n", text);
      LLVMDisposeMessage(text);
    }
    if (jitkit_add_module(engine, module, err, sizeof err) != JITKIT_OK) {
      fprintf(stderr, "jitkit_add_module: %s\n", err);
      return 1;
    }
    LLVMDisposeModule(module);
    LLVMContextDispose(context);
    if (jitkit_lookup(engine, "aigen_join_kernel", &entry, err, sizeof err) !=
        JITKIT_OK) {
      fprintf(stderr, "jitkit_lookup: %s\n", err);
      return 1;
    }
    kernel = (void (*)(aigen_join_io *))entry;
    jitkit_ledger_read(engine, &ledger);

    if (plan.sorted_merge) {
      /* Dense merge overwrites [0, groups_seen) and must not read prior output. */
      memset(keys, 0x5A, capacity * sizeof *keys);
      if (plan.compact_counts)
        memset(counts32, 0x5A, capacity * sizeof *counts32);
      else
        memset(counts, 0x5A, capacity * sizeof *counts);
      memset(sums, 0x5A,
             (size_t)capacity * aigen_join_sums_stride(&plan) * sizeof *sums);
      memset(carried, 0x5A,
             (size_t)capacity * AIGEN_JOIN_MAX_CARRIED * sizeof *carried);
    } else {
      memset(keys, 0, capacity * sizeof *keys);
      if (plan.compact_counts)
        memset(counts32, 0, capacity * sizeof *counts32);
      else
        memset(counts, 0, capacity * sizeof *counts);
      memset(sums, 0,
             (size_t)capacity * aigen_join_sums_stride(&plan) * sizeof *sums);
      memset(carried, 0,
             (size_t)capacity * AIGEN_JOIN_MAX_CARRIED * sizeof *carried);
    }
    kernel(&io);

    /* Exactness: densify both sides, sort by key, merge-compare. A per-group
     * linear scan over the table is O(groups x capacity), which on SF1 is a
     * hang, not a gate. */
    {
      aigen_join_group *reference_dense;
      aigen_join_group *kernel_dense;
      size_t reference_count = 0;
      size_t kernel_count = 0;
      size_t left = 0;
      size_t right = 0;

      reference_dense = malloc((size_t)capacity * sizeof *reference_dense);
      kernel_dense = malloc((size_t)capacity * sizeof *kernel_dense);
      if (reference_dense == NULL || kernel_dense == NULL) {
        fprintf(stderr, "out of memory densifying %u groups\n", capacity);
        return 1;
      }
      for (size_t index = 0; index < capacity; ++index)
        if (groups[index].key != 0)
          reference_dense[reference_count++] = groups[index];
      {
        const size_t kernel_limit =
            plan.sorted_merge ? (size_t)io.groups_seen : capacity;
        for (size_t index = 0; index < kernel_limit; ++index) {
          if (!plan.sorted_merge && keys[index] == 0)
            continue;
          kernel_dense[kernel_count].key = (int32_t)keys[index];
          kernel_dense[kernel_count].count =
              plan.compact_counts ? counts32[index] : counts[index];
          memset(kernel_dense[kernel_count].sums, 0,
                 sizeof kernel_dense[kernel_count].sums);
          memcpy(kernel_dense[kernel_count].sums,
                 &sums[(size_t)index * aigen_join_sums_stride(&plan)],
                 (size_t)plan.aggregate_count * sizeof(double));
          memcpy(kernel_dense[kernel_count].carried,
                 &carried[index * AIGEN_JOIN_MAX_CARRIED],
                 sizeof kernel_dense[kernel_count].carried);
          kernel_count += 1;
        }
      }
      qsort(reference_dense, reference_count, sizeof *reference_dense,
            compare_join_groups);
      qsort(kernel_dense, kernel_count, sizeof *kernel_dense,
            compare_join_groups);
      if (reference_count != kernel_count) {
        fprintf(stderr, "group count: reference %zu vs kernel %zu\n",
                reference_count, kernel_count);
        mismatched_groups = 1;
      }
      while (left < reference_count && right < kernel_count) {
        const aigen_join_group *expected = &reference_dense[left];
        const aigen_join_group *actual = &kernel_dense[right];
        if (expected->key < actual->key) {
          mismatched_groups += 1;
          left += 1;
          continue;
        }
        if (expected->key > actual->key) {
          mismatched_groups += 1;
          right += 1;
          continue;
        }
        if (expected->count != actual->count ||
            expected->sums[0] != actual->sums[0]) {
          mismatched_groups += 1;
          if (mismatched_groups < 4)
            fprintf(stderr,
                    "mismatch key %d: reference count=%llu sum=%.6f carried=%d "
                    "vs kernel count=%llu sum=%.6f carried=%d\n",
                    expected->key, (unsigned long long)expected->count,
                    expected->sums[0], expected->carried[0],
                    (unsigned long long)actual->count, actual->sums[0],
                    actual->carried[0]);
        } else {
          for (size_t carried_index = 0;
               carried_index < layout.carried_count; ++carried_index) {
            if (expected->carried[carried_index] !=
                actual->carried[carried_index]) {
              mismatched_groups += 1;
              if (mismatched_groups < 4)
                fprintf(stderr,
                        "mismatch key %d carried[%zu]: reference=%d kernel=%d\n",
                        expected->key, carried_index,
                        expected->carried[carried_index],
                        actual->carried[carried_index]);
              break;
            }
          }
        }
        left += 1;
        right += 1;
      }
      if (left != reference_count || right != kernel_count)
        mismatched_groups += 1;
      free(reference_dense);
      free(kernel_dense);
    }
    {
      /* The digest only needs the top rows; dense + capacity-sized copy is what
       * aigen_join_top_digest expects, so hand it a temporary view. */
      aigen_join_group *copy_kernel = malloc((size_t)capacity * sizeof *copy_kernel);
      if (copy_kernel != NULL) {
        memset(copy_kernel, 0, (size_t)capacity * sizeof *copy_kernel);
        {
          const size_t kernel_limit =
              plan.sorted_merge ? (size_t)io.groups_seen : capacity;
          for (size_t index = 0; index < kernel_limit; ++index) {
            if (!plan.sorted_merge && keys[index] == 0)
              continue;
            copy_kernel[index].key = (int32_t)keys[index];
            copy_kernel[index].count =
                plan.compact_counts ? counts32[index] : counts[index];
            memcpy(copy_kernel[index].sums,
                   &sums[(size_t)index * aigen_join_sums_stride(&plan)],
                   (size_t)plan.aggregate_count * sizeof(double));
            memcpy(copy_kernel[index].carried,
                   &carried[index * AIGEN_JOIN_MAX_CARRIED],
                   sizeof copy_kernel[index].carried);
          }
        }
        kernel_digest = aigen_join_top_digest(copy_kernel, capacity, 10,
                                              kernel_answer,
                                              sizeof kernel_answer);
        if (strcmp(query, "q2") == 0)
          format_q2_answer(copy_kernel, capacity, kernel_answer,
                           sizeof kernel_answer);
        else if (strcmp(query, "q4") == 0)
          format_q4_answer(copy_kernel, capacity, kernel_answer,
                           sizeof kernel_answer);
        else if (strcmp(query, "q10") == 0)
          format_q10_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        else if (strcmp(query, "q8") == 0)
          format_q8_answer(copy_kernel, capacity, kernel_answer,
                           sizeof kernel_answer);
        else if (strcmp(query, "q7") == 0)
          format_q7_answer(copy_kernel, capacity, kernel_answer,
                           sizeof kernel_answer);
        else if (strcmp(query, "q5") == 0)
          format_q5_answer(copy_kernel, capacity, kernel_answer,
                           sizeof kernel_answer);
        else if (strcmp(query, "q13") == 0)
          format_q13_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        else if (strcmp(query, "q17") == 0)
          format_q17_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        else if (strcmp(query, "q18") == 0)
          format_q18_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        else if (strcmp(query, "q12") == 0)
          format_q12_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer, q12_pass == 0);
        else if (strcmp(query, "q14") == 0)
          format_q14_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer, q14_single);
        else if (strcmp(query, "q15") == 0)
          format_q15_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        else if (strcmp(query, "q11") == 0)
          format_q11_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        else if (strcmp(query, "q19") == 0)
          format_q19_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        else if (strcmp(query, "q22") == 0)
          format_q22_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        else if (strcmp(query, "q9") == 0)
          format_q9_answer(copy_kernel, capacity, kernel_answer,
                           sizeof kernel_answer);
        else if (strcmp(query, "q16") == 0)
          format_q16_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        else if (strcmp(query, "q20") == 0)
          format_q20_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        else if (strcmp(query, "q21") == 0)
          format_q21_answer(copy_kernel, capacity, kernel_answer,
                            sizeof kernel_answer);
        free(copy_kernel);
      }
    }

    for (run = 0; run < repeats; ++run) {
      const uint64_t start = now_ns();
      if (!plan.sorted_merge) {
        memset(keys, 0, capacity * sizeof *keys);
        if (plan.compact_counts)
          memset(counts32, 0, capacity * sizeof *counts32);
        else
          memset(counts, 0, capacity * sizeof *counts);
        memset(sums, 0, (size_t)capacity * aigen_join_sums_stride(&plan) * sizeof *sums);
        memset(bloom, 0, plan.bloom_bits / 8);
      }
      kernel(&io);
      kernel_samples[run] = now_ns() - start;
    }
    qsort(kernel_samples, (size_t)repeats, sizeof *kernel_samples, cmp_u64);
    if (plan.semi_filter) {
      for (run = 0; run < repeats; ++run) {
        const uint64_t start = now_ns();
        if (aigen_join_semi_fill(&customer, "c_custkey", &segment_predicate, 1,
                                 &semi, err, sizeof err) != AIGEN_OK) {
          fprintf(stderr, "semi join: %s\n", err);
          return 1;
        }
        semi_samples[run] = now_ns() - start;
      }
      qsort(semi_samples, (size_t)repeats, sizeof *semi_samples, cmp_u64);
      semi_median_ns = semi_samples[repeats / 2];
      for (run = 0; run < repeats; ++run) {
        const uint64_t start = now_ns();
        if (aigen_join_semi_fill(&customer, "c_custkey", &segment_predicate, 1,
                                 &semi, err, sizeof err) != AIGEN_OK) {
          fprintf(stderr, "semi join: %s\n", err);
          return 1;
        }
        kernel(&io);
        total_samples[run] = now_ns() - start;
      }
      qsort(total_samples, (size_t)repeats, sizeof *total_samples, cmp_u64);
      total_median_ns = total_samples[repeats / 2];
      semi_key_count = semi.key_count;
    } else {
      total_median_ns = kernel_samples[repeats / 2];
    }

    /* Phase split with the same kernel: one flag per phase decides which loop
     * runs, so build-only and probe-only are the same generated code. Sorted
     * merge is one fused pass, so it has no phase split to time. */
    if (!plan.sorted_merge) {
      memset(keys, 0, capacity * sizeof *keys);
      if (plan.compact_counts)
        memset(counts32, 0, capacity * sizeof *counts32);
      else
        memset(counts, 0, capacity * sizeof *counts);
      memset(sums, 0, (size_t)capacity * aigen_join_sums_stride(&plan) * sizeof *sums);
      io.run_build = 1;
      io.run_probe = 0;
      {
        const uint64_t start = now_ns();
        kernel(&io);
        phase_build_ns = now_ns() - start;
      }
      io.run_build = 0;
      io.run_probe = 1;
      {
        const uint64_t start = now_ns();
        kernel(&io);
        phase_probe_ns = now_ns() - start;
      }
      io.run_build = 1;
      io.run_probe = 1;
    }

    /* Runtime filter off: same kernel, one io flag, so the delta is the filter
     * and nothing else. */
    {
      uint64_t *without = calloc((size_t)repeats, sizeof *without);
      if (without != NULL) {
        io.runtime_filter = 0;
        for (run = 0; run < repeats; ++run) {
          const uint64_t start = now_ns();
          if (!plan.sorted_merge) {
            memset(keys, 0, capacity * sizeof *keys);
            if (plan.compact_counts)
              memset(counts32, 0, capacity * sizeof *counts32);
            else
              memset(counts, 0, capacity * sizeof *counts);
            memset(sums, 0, (size_t)capacity * aigen_join_sums_stride(&plan) * sizeof *sums);
          }
          kernel(&io);
          without[run] = now_ns() - start;
        }
        qsort(without, (size_t)repeats, sizeof *without, cmp_u64);
        filter_off_ns = without[repeats / 2];
        free(without);
        io.runtime_filter = plan.runtime_filter;
      }
    }
    runtime_filtered = stats.runtime_filtered;

    /* Auto-bench data and hardware metrics: one untimed profile pass after all
     * timing samples, so PMU setup never enters a reported latency. */
    if (!plan.sorted_merge) {
      memset(keys, 0, capacity * sizeof *keys);
      if (plan.compact_counts)
        memset(counts32, 0, capacity * sizeof *counts32);
      else
        memset(counts, 0, capacity * sizeof *counts);
      memset(sums, 0,
             (size_t)capacity * aigen_join_sums_stride(&plan) * sizeof *sums);
      memset(bloom, 0, plan.bloom_bits / 8);
    }
    aigen_autobench_hw_open(&hardware);
    aigen_autobench_hw_begin(&hardware);
    kernel(&io);
    aigen_autobench_hw_end(&hardware);
    memset(&workload, 0, sizeof workload);
    workload.build_rows = build.rows;
    workload.probe_rows = probe.rows;
    workload.groups = stats.groups;
    workload.joined_rows = stats.joined_rows;
    workload.build_attempts = stats.build_attempts;
    workload.probe_attempts = stats.probe_attempts;
    workload.capacity = capacity;
    workload.build_predicates = plan.build.predicate_count;
    workload.probe_predicates = plan.probe.predicate_count;
    workload.sorted_merge = plan.sorted_merge;
    workload.build_mask = plan.build_mask;
    workload.skip_mask = plan.skip_mask;
    workload.match_mask = plan.match_mask;
    workload.probe_skip_block = plan.probe_skip_block;
    workload.probe_skip_binary = plan.probe_skip_binary;
    workload.match_prefetch = plan.match_prefetch;
    workload.carried_columns = plan.carried_count;
    workload.aggregates = plan.aggregate_count;

    printf("{\"schema\":1,\"query\":\"%s\",\"build_rows\":%llu,"
           "\"probe_rows\":%llu,\"capacity\":%u,\"groups\":%llu,"
           "\"joined_rows\":%llu,\"reference_median_ns\":%llu,"
           "\"kernel_median_ns\":%llu,\"kernel_best_ns\":%llu,"
           "\"kernel_digest\":\"%016llx\",\"kernel_answer\":\"%s\","
           "\"mismatched_groups\":%d,\"object_bytes\":%llu,"
           "\"compile_cpu_ns\":%llu,\"phase_build_ns\":%llu,"
           "\"phase_probe_ns\":%llu,\"probe_attempts\":%llu,"
           "\"probe_steps\":%llu,\"build_attempts\":%llu,"
           "\"build_steps\":%llu,\"runtime_filtered\":%llu,"
           "\"kernel_filter_off_ns\":%llu,\"bloom_bits\":%u,"
           "\"radix_order_ns\":%llu,\"partition_ns\":%llu,"
           "\"compact_sums\":%d,\"compact_counts\":%d,"
           "\"blocked_bloom\":%d,\"hoist_pointers\":%d,\"block_predicate\":%d,"
           "\"probe_skip_block\":%d,\"probe_skip_binary\":%d,"
           "\"match_prefetch\":%d,\"semi_filter_vec\":%d,"
           "\"build_mask\":%d,\"build_mask_fast\":%d,\"build_mask_vec\":%d,"
           "\"skip_mask\":%d,\"match_mask\":%d,\"wide_skip\":%d,"
           "\"sorted_merge\":%d,\"defer_group_accum\":%d,"
           "\"bitmap_filter\":%d,"
           "\"runtime_filter\":%d,\"runtime_filter_policy\":\"%s\","
           "\"runtime_filter_load\":%.4f,\"runtime_filter_reject\":%.4f,"
           "\"runtime_filter_score\":%.4f,"
           "\"semi_filter\":%d,\"semi_median_ns\":%llu,"
           "\"total_median_ns\":%llu,\"semi_key_count\":%llu,"
           "\"workload\":",
           query,
           (unsigned long long)build.rows, (unsigned long long)probe.rows,
           capacity, (unsigned long long)stats.groups,
           (unsigned long long)stats.joined_rows,
           (unsigned long long)samples[repeats / 2],
           (unsigned long long)kernel_samples[repeats / 2],
           (unsigned long long)kernel_samples[0],
           (unsigned long long)kernel_digest, kernel_answer, mismatched_groups,
           (unsigned long long)ledger.generated_bytes,
           (unsigned long long)ledger.compile_cpu_ns,
           (unsigned long long)phase_build_ns,
           (unsigned long long)phase_probe_ns,
           (unsigned long long)stats.probe_attempts,
           (unsigned long long)stats.probe_steps,
           (unsigned long long)stats.build_attempts,
           (unsigned long long)stats.build_steps,
           (unsigned long long)runtime_filtered,
           (unsigned long long)filter_off_ns, plan.bloom_bits,
           (unsigned long long)order_ns, (unsigned long long)partition_ns,
           plan.compact_sums ? 1 : 0, plan.compact_counts ? 1 : 0,
           plan.blocked_bloom ? 1 : 0, plan.hoist_pointers ? 1 : 0,
           plan.block_predicate ? 1 : 0, plan.probe_skip_block,
           plan.probe_skip_binary ? 1 : 0, plan.match_prefetch ? 1 : 0,
           plan.semi_filter_vec ? 1 : 0,
           plan.build_mask ? 1 : 0, plan.build_mask_fast ? 1 : 0,
           plan.build_mask_vec ? 1 : 0, plan.skip_mask ? 1 : 0,
           plan.match_mask ? 1 : 0, plan.wide_skip ? 1 : 0,
           plan.sorted_merge ? 1 : 0, plan.defer_group_accum ? 1 : 0,
           plan.bitmap_filter ? 1 : 0,
           plan.runtime_filter ? 1 : 0, runtime_filter_policy,
           runtime_filter_load, runtime_filter_reject, runtime_filter_score,
           plan.semi_filter ? 1 : 0,
           (unsigned long long)semi_median_ns,
           (unsigned long long)total_median_ns,
           (unsigned long long)semi_key_count);
    aigen_autobench_workload_print_json(stdout, &workload);
    printf(",\"hardware\":");
    aigen_autobench_hw_print_json(stdout, &hardware);
    printf(",\"arm\":\"kernel\"}\n");
    aigen_autobench_hw_close(&hardware);
    fprintf(stderr,
            "join kernel: median=%.2f ms total=%.2f ms object=%llu B "
            "compile=%.1f ms mismatched_groups=%d\n",
            (double)kernel_samples[repeats / 2] / 1e6,
            (double)total_median_ns / 1e6,
            (unsigned long long)ledger.generated_bytes,
            (double)ledger.compile_cpu_ns / 1e6, mismatched_groups);
    jitkit_destroy(engine, NULL, err, sizeof err);
  }

  fprintf(stderr,
          "join: build=%llu probe=%llu groups=%llu joined=%llu median=%.2f ms\n",
          (unsigned long long)build.rows, (unsigned long long)probe.rows,
          (unsigned long long)stats.groups,
          (unsigned long long)stats.joined_rows,
          (double)samples[repeats / 2] / 1e6);

  free(groups);
  free(copy);
  free(samples);
  free(kernel_samples);
  free(semi_samples);
  free(total_samples);
  free(keys);
  free(sums);
  free(counts);
  free(counts32);
  free(carried);
  free(bloom);
  if (have_customer) {
    aigen_join_semi_release(&semi);
    aigen_dataset_close(&customer);
  }
  aigen_dataset_close(&build);
  aigen_dataset_close(&probe);
  return 0;
}
