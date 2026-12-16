// The plan library. Pure C, no LLVM: Fil-C gates this file.

#include "aigen_plans.h"

#include <string.h>

const char *aigen_plan_kind_name(aigen_plan_kind kind) {
  switch (kind) {
  case AIGEN_PLAN_Q1:
    return "q1";
  case AIGEN_PLAN_Q1X:
    return "q1x";
  case AIGEN_PLAN_Q1_NOAVG:
    return "q1_noavg";
  case AIGEN_PLAN_PROBE_SCAN:
    return "probe_scan";
  case AIGEN_PLAN_Q6:
    return "q6";
  case AIGEN_PLAN_Q1X_OPEN:
    return "q1x_open";
  case AIGEN_PLAN_Q6_WIDE:
    return "q6_wide";
  case AIGEN_PLAN_Q6_WIDE_NOPRUNE:
    return "q6_wide_noprune";
  case AIGEN_PLAN_Q1_DATE:
    return "q1_date";
  }
  return "unknown";
}

int aigen_plan_kind_is_diagnostic(aigen_plan_kind kind) {
  /* The probe isolates a cost inside one plan; the open-domain plan measures
   * one plan against its closed-domain twin. Neither is a ranked candidate:
   * there is nothing of the same shape to compare against. */
  return kind == AIGEN_PLAN_PROBE_SCAN;
}

int aigen_plan_kind_parse(const char *name, aigen_plan_kind *out) {
  if (name == NULL || out == NULL)
    return 0;
  if (strcmp(name, "q1") == 0)
    *out = AIGEN_PLAN_Q1;
  else if (strcmp(name, "q1x") == 0)
    *out = AIGEN_PLAN_Q1X;
  else if (strcmp(name, "q1_noavg") == 0)
    *out = AIGEN_PLAN_Q1_NOAVG;
  else if (strcmp(name, "probe_scan") == 0)
    *out = AIGEN_PLAN_PROBE_SCAN;
  else if (strcmp(name, "q6") == 0)
    *out = AIGEN_PLAN_Q6;
  else if (strcmp(name, "q1x_open") == 0)
    *out = AIGEN_PLAN_Q1X_OPEN;
  else if (strcmp(name, "q6_wide") == 0)
    *out = AIGEN_PLAN_Q6_WIDE;
  else if (strcmp(name, "q6_wide_noprune") == 0)
    *out = AIGEN_PLAN_Q6_WIDE_NOPRUNE;
  else if (strcmp(name, "q1_date") == 0)
    *out = AIGEN_PLAN_Q1_DATE;
  else
    return 0;
  return 1;
}

aigen_plan aigen_plan_build(aigen_plan_kind kind) {
  static const aigen_expr one = {.kind = AIGEN_EXPR_CONST, .constant = 1.0};
  static const aigen_expr price = {.kind = AIGEN_EXPR_COLUMN,
                                   .column = "l_extendedprice"};
  static const aigen_expr discount = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_discount"};
  static const aigen_expr tax = {.kind = AIGEN_EXPR_COLUMN, .column = "l_tax"};
  static const aigen_expr quantity = {.kind = AIGEN_EXPR_COLUMN,
                                      .column = "l_quantity"};
  static aigen_expr minus_discount;
  static aigen_expr disc_price;
  static aigen_expr charge;
  static aigen_expr one_plus_tax;
  static aigen_plan plan;

  /* (1 - discount), price * (1 - discount), price * (1 - discount) * (1 + tax) */
  one_plus_tax.kind = AIGEN_EXPR_ADD;
  one_plus_tax.left = &one;
  one_plus_tax.right = &tax;
  minus_discount.kind = AIGEN_EXPR_SUB;
  minus_discount.left = &one;
  minus_discount.right = &discount;
  disc_price.kind = AIGEN_EXPR_MUL;
  disc_price.left = &price;
  disc_price.right = &minus_discount;
  charge.kind = AIGEN_EXPR_MUL;
  charge.left = &disc_price;
  charge.right = &one_plus_tax;

  memset(&plan, 0, sizeof plan);
  plan.predicates[0].column = "l_shipdate";
  plan.predicates[0].op = AIGEN_CMP_LE;
  plan.predicates[0].value_int = 10471; /* 1998-09-02, days since epoch */
  plan.predicate_count = 1;
  plan.group_keys[0].column = "l_returnflag";
  plan.group_keys[0].values = "ANR";
  plan.group_keys[0].value_count = 3;
  plan.group_keys[1].column = "l_linestatus";
  plan.group_keys[1].values = "FO";
  plan.group_keys[1].value_count = 2;
  plan.group_key_count = 2;
  plan.group_capacity = 6;
  if (kind == AIGEN_PLAN_Q1X) {
    plan.group_keys[2].column = "l_shipinstruct";
    plan.group_keys[2].values = "DCNT";
    plan.group_keys[2].value_count = 4;
    plan.group_key_count = 3;
    plan.group_capacity = 24;
  }
  plan.aggregates[0].kind = AIGEN_AGG_SUM;
  plan.aggregates[0].value = &quantity;
  plan.aggregates[1].kind = AIGEN_AGG_SUM;
  plan.aggregates[1].value = &price;
  plan.aggregates[2].kind = AIGEN_AGG_SUM;
  plan.aggregates[2].value = &disc_price;
  plan.aggregates[3].kind = AIGEN_AGG_SUM;
  plan.aggregates[3].value = &charge;
  plan.aggregates[4].kind = AIGEN_AGG_SUM;
  plan.aggregates[4].value = &discount;
  plan.aggregates[5].kind = AIGEN_AGG_COUNT;
  plan.aggregates[6].kind = AIGEN_AGG_AVG;
  plan.aggregates[6].value = &quantity;
  plan.aggregates[7].kind = AIGEN_AGG_AVG;
  plan.aggregates[7].value = &discount;
  plan.aggregate_count = kind == AIGEN_PLAN_Q1_NOAVG   ? 6
                         : kind == AIGEN_PLAN_PROBE_SCAN ? 6
                                                         : 8;
  plan.strategy = AIGEN_STRATEGY_SCALAR;
  if (kind == AIGEN_PLAN_Q1_DATE) {
    /* One year of ship dates instead of the Q1 cutoff: ~14% of rows, and the
     * blocks outside that year can be skipped. */
    plan.predicates[0].column = "l_shipdate";
    plan.predicates[0].op = AIGEN_CMP_GE;
    plan.predicates[0].value_int = 8766; /* 1994-01-01 */
    plan.predicates[1].column = "l_shipdate";
    plan.predicates[1].op = AIGEN_CMP_LT;
    plan.predicates[1].value_int = 9131; /* 1995-01-01 */
    plan.predicate_count = 2;
    plan.block_skip = 1;
    return plan;
  }
  if (kind == AIGEN_PLAN_Q1X_OPEN) {
    /* Same columns as q1x, but the domains are undeclared. */
    plan.group_keys[0].values = NULL;
    plan.group_keys[0].value_count = 0;
    plan.group_keys[1].values = NULL;
    plan.group_keys[1].value_count = 0;
    plan.group_keys[2].column = "l_shipinstruct";
    plan.group_keys[2].values = NULL;
    plan.group_keys[2].value_count = 0;
    plan.group_key_count = 3;
    plan.group_capacity = 62;
    plan.strategy = AIGEN_STRATEGY_HASH_GROUP;
    return plan;
  }
  if (kind == AIGEN_PLAN_Q6 || kind == AIGEN_PLAN_Q6_WIDE ||
      kind == AIGEN_PLAN_Q6_WIDE_NOPRUNE) {
    /* Q6 keeps about 1.9% of the rows: a date range, a discount band and a
     * quantity bound, with one aggregate and no group. This is the plan shape
     * the prefilter model (feedback/0004) predicted would favour compaction,
     * so it is the case that tests the model outside Q1's 98.6% selectivity. */
    static const aigen_expr discount_expr = {.kind = AIGEN_EXPR_COLUMN,
                                             .column = "l_discount"};
    static const aigen_expr price_expr = {.kind = AIGEN_EXPR_COLUMN,
                                          .column = "l_extendedprice"};
    static aigen_expr revenue;
    memset(&plan, 0, sizeof plan);
    plan.predicates[0].column = "l_shipdate";
    plan.predicates[0].op = AIGEN_CMP_GE;
    plan.predicates[0].value_int = 8766; /* 1994-01-01 */
    plan.predicates[1].column = "l_shipdate";
    plan.predicates[1].op = AIGEN_CMP_LT;
    plan.predicates[1].value_int = 9131; /* 1995-01-01 */
    plan.predicates[2].column = "l_discount";
    plan.predicates[2].op = AIGEN_CMP_GE;
    plan.predicates[2].value_f64 = 0.05;
    plan.predicates[3].column = "l_discount";
    plan.predicates[3].op = AIGEN_CMP_LE;
    plan.predicates[3].value_f64 = 0.07;
    plan.predicate_count = 4;
    plan.group_key_count = 0;
    plan.group_capacity = 1;
    revenue.kind = AIGEN_EXPR_MUL;
    revenue.left = &price_expr;
    revenue.right = &discount_expr;
    plan.aggregates[0].kind = AIGEN_AGG_SUM;
    plan.aggregates[0].value = &revenue;
    plan.aggregates[1].kind = AIGEN_AGG_COUNT;
    plan.aggregate_count = 2;
    plan.strategy = AIGEN_STRATEGY_SCALAR;
    if (kind != AIGEN_PLAN_Q6) {
      /* Eight aggregates over nested expressions: revenue plus charge, the
       * quantity-weighted revenue, and the square-free discount terms. The work
       * is arithmetic and accumulator traffic, which is what a "heavy" plan
       * should be. */
      static const aigen_expr quantity_expr = {.kind = AIGEN_EXPR_COLUMN,
                                               .column = "l_quantity"};
      static const aigen_expr tax_expr = {.kind = AIGEN_EXPR_COLUMN,
                                          .column = "l_tax"};
      static aigen_expr one_plus_tax;
      static aigen_expr charge;
      static aigen_expr qty_revenue;
      static aigen_expr qty_charge;
      static aigen_expr squared;
      static aigen_expr scaled;
      one_plus_tax.kind = AIGEN_EXPR_ADD;
      one_plus_tax.left = &one;
      one_plus_tax.right = &tax_expr;
      charge.kind = AIGEN_EXPR_MUL;
      charge.left = &revenue;
      charge.right = &one_plus_tax;
      qty_revenue.kind = AIGEN_EXPR_MUL;
      qty_revenue.left = &quantity_expr;
      qty_revenue.right = &revenue;
      qty_charge.kind = AIGEN_EXPR_MUL;
      qty_charge.left = &quantity_expr;
      qty_charge.right = &charge;
      squared.kind = AIGEN_EXPR_MUL;
      squared.left = &revenue;
      squared.right = &revenue;
      scaled.kind = AIGEN_EXPR_MUL;
      scaled.left = &squared;
      scaled.right = &quantity_expr;
      plan.aggregates[2].kind = AIGEN_AGG_SUM;
      plan.aggregates[2].value = &charge;
      plan.aggregates[3].kind = AIGEN_AGG_SUM;
      plan.aggregates[3].value = &qty_revenue;
      plan.aggregates[4].kind = AIGEN_AGG_SUM;
      plan.aggregates[4].value = &qty_charge;
      plan.aggregates[5].kind = AIGEN_AGG_SUM;
      plan.aggregates[5].value = &squared;
      plan.aggregates[6].kind = AIGEN_AGG_SUM;
      plan.aggregates[6].value = &scaled;
      plan.aggregates[7].kind = AIGEN_AGG_AVG;
      plan.aggregates[7].value = &quantity_expr;
      plan.aggregate_count = 8;
      plan.block_skip = kind == AIGEN_PLAN_Q6_WIDE ? 1 : 0;
    }
    return plan;
  }
  if (kind == AIGEN_PLAN_PROBE_SCAN) {
    /* One COUNT aggregate, placed in the first slot so the accumulator block
     * stays the same size as the measured plans. */
    plan.aggregate_count = 1;
    plan.aggregates[0].kind = AIGEN_AGG_COUNT;
    plan.aggregates[0].value = NULL;
  }
  return plan;
}
