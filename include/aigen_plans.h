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
  AIGEN_PLAN_Q1_NOAVG = 2,
  /* Cost isolation, not a query: the same scan, predicate and group index as
   * `q1_noavg`, but COUNT is the only aggregate. The difference between this
   * and `q1_noavg` on the same host is the cost of the five sum accumulations,
   * which is how the next candidate gets chosen without a profiler run. */
  AIGEN_PLAN_PROBE_SCAN = 3,
  /* TPC-H Q6: a selective conjunctive predicate (about 1.9% of rows), one
   * aggregate, no group. The case the prefilter model says should favour
   * compaction. */
  AIGEN_PLAN_Q6 = 4,
  /* The same three keys as q1x, declared as an *open* domain: the generator
   * cannot index a group, it must pack a key and hash. This is the boundary
   * case for the closed-domain advantage. */
  AIGEN_PLAN_Q1X_OPEN = 5,
  /* A heavy multi-expression aggregate over the same selective predicate, with
   * block pruning enabled: the scan cost is replaced by a few block tests, so
   * the arithmetic is what the measurement sees. */
  AIGEN_PLAN_Q6_WIDE = 6,
  /* The same query without block pruning, so the grid can price pruning. */
  AIGEN_PLAN_Q6_WIDE_NOPRUNE = 7,
  /* The q1 aggregate shape behind a single narrow date range: the predicate is
   * cluster-aligned with the row order, which is the case where block pruning
   * has something to skip. */
  AIGEN_PLAN_Q1_DATE = 8
} aigen_plan_kind;

#define AIGEN_PLAN_KIND_COUNT 9

const char *aigen_plan_kind_name(aigen_plan_kind kind);

/* A diagnostic plan does less work by construction (it drops aggregates to
 * isolate a cost). It must be measured and reported, but it can never win a
 * comparison against a query plan: comparing them ranks a smaller job as
 * faster. */
int aigen_plan_kind_is_diagnostic(aigen_plan_kind kind);
int aigen_plan_kind_parse(const char *name, aigen_plan_kind *out);

/* Returns the plan with `strategy` left at its default; the caller chooses the
 * strategy and validates before generating. */
aigen_plan aigen_plan_build(aigen_plan_kind kind);

#ifdef __cplusplus
}
#endif

#endif /* AIGEN_PLANS_H */
