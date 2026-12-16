/* The plan library: query shapes the generator and the auto-bench share.
 *
 * A plan is data, and these are the shapes this milestone knows. They live in
 * one translation unit so the benchmark, the auto-bench and the comparison
 * script cannot drift into measuring three different queries.
 */
#ifndef AIGEN_PLANS_H
#define AIGEN_PLANS_H

#include "aigen.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  /* Two one-byte group keys (3 x 2 = 6 groups), eight aggregates including two
   * AVG. The milestone-one shape. */
  AIGEN_PLAN_Q1 = 0,
  /* Three group keys (3 x 2 x 4 = 24 groups): a wider accumulator block, a
   * longer index computation, and a domain that no longer fits in registers.
   * The third key is l_shipinstruct because its first bytes are distinct
   * (D/C/N/T); l_shipmode is not, and a duplicate value in a domain is refused. */
  AIGEN_PLAN_Q1X = 1,
  /* Two keys and six aggregates: AVG is dropped because it is derivable from
   * SUM and COUNT. Tests whether the extra accumulations are worth their cost. */
  AIGEN_PLAN_Q1_NOAVG = 2
} aigen_plan_kind;

#define AIGEN_PLAN_KIND_COUNT 3

const char *aigen_plan_kind_name(aigen_plan_kind kind);
int aigen_plan_kind_parse(const char *name, aigen_plan_kind *out);

/* Returns the plan with `strategy` left at its default; the caller chooses the
 * strategy and validates before generating. */
aigen_plan aigen_plan_build(aigen_plan_kind kind);

#ifdef __cplusplus
}
#endif

#endif /* AIGEN_PLANS_H */
