# Optimization patterns and rules

`ai-gen` records optimization knowledge as declarative, per-case patterns
rather than a global policy.

The machine-readable catalog lives in `scripts/optimization_patterns.py`;
`scripts/auto_plan.py` evaluates its rules only against normalized workload
and hardware facts from auto-bench receipts.

Query names are not inputs to the rules.

A rule match is a falsifiable hypothesis.

It does not enter `optimization_models.above_margin_candidates`, does not
change a plan default, and cannot replace a paired grid with the predeclared
1% floor and exact oracle.

Regime patterns document the path that a measured case currently uses; they
are audited by receipts, not promoted by naming them.

## Rule-backed patterns

| Pattern                         | Kind      | Rule over normalized facts                                                                                                    | Sedimented lever                                                                                                                                              | Evidence                            |
| ------------------------------- | --------- | ----------------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------- | ----------------------------------- |
| `row_local_predicate_closure`   | candidate | `sorted_merge == 1` and `probe_predicates >= 2`                                                                               | export the row-local closure as one i32 flag, then re-admit mask/skip paths under a paired grid                                                               | Q12 0118, Q19 0129, Q7/Q14/Q15 0137 |
| `sparse_sorted_merge_admission` | regime    | `sorted_merge == 1`, `build_passing_ratio <= 0.05`, `join_ratio <= 0.01`                                                      | keep sparse skip-block or match-mask admission; do not force dense masks                                                                                      | Q5 0125, Q17 0128, Q19 0129         |
| `dense_deferred_group_accum`    | regime    | `sorted_merge == 1`, `join_ratio >= 0.25`, `groups_per_probe >= 0.05`                                                         | keep dense deferred group accumulation and mask compaction                                                                                                    | Q13 0126, Q18 0124                  |
| `small_build_domain_fold`       | regime    | `build_rows <= 1000`, `groups <= 1024`, `probe_rows >= 1000000`                                                               | encode composite or row-local keys into a small dense build domain and fold after the generic pass                                                            | Q22 0130, Q9 0131                   |
| `carried_attribute_fold`        | regime    | `sorted_merge == 1`, `carried_columns >= 1`                                                                                   | carry minimal build attributes for exact top-k, argmin or ordered output in the formatter                                                                     | Q10 0116, Q18 0122, Q16 0132        |
| `distinct_pair_probe_count`     | regime    | `sorted_merge == 1`, no predicates, `join_ratio >= 0.9`, `groups_per_probe <= 0.2`                                            | export anti-join or presence closure so the generic COUNT counts pre-closed probe rows or distinct pairs                                                      | Q16 0132, Q21 0133                  |
| `rare_dimension_closure_count`  | regime    | `sorted_merge == 1`, no predicates, `join_ratio >= 0.9`, `build_rows <= 1000`, `carried_columns >= 1`                         | fold correlated presence, nested threshold or argmin closures into pre-closed probe rows/keys, count per rare carried key, exact output ordering in formatter | Q21 0133, Q20 0134, Q2 0135         |
| `small_sorted_merge_skip_block` | candidate | `sorted_merge == 1`, no predicates, `build_rows <= 1024`, `probe_rows <= 8192`, old `skip_mask == 1`, `probe_skip_block == 0` | admit `probe_skip_block=2` with scalar match instead of wide masks for tiny closure joins                                                                     | Q2/Q20/Q21 A/B 0139                 |

The plan JSON contains `optimization_patterns.catalog`, per-scenario matches
under `scenario_matches`, aggregated `matched_patterns`, and separate
`candidate_hypotheses`.

Tests in `tests/test_auto_plan.py` verify that the same facts match the same
patterns under different query ids and that a pattern match never promotes a
candidate without measurement.

Round 0137 promoted row-local closures on Q7/Q14/Q15. Each default probe plan
now reports one predicate, so no candidate hypothesis remains.

Round 0139 promoted tiny predicate-free sorted merges to `probe_skip_block=2`
with the scalar match loop.

The candidate rule matches the old wide-mask facts (`skip_mask=1`,
`probe_skip_block=0`); refreshed receipts report the promoted scalar facts and
still leave zero candidate hypotheses.

The suite plan therefore emits `next_action=terminal` for the declared suite.
A future receipt matching an unmeasured candidate reopens the loop.

## Documented patterns without a workload-only rule

Some measured patterns depend on plan or expression semantics that
auto-bench does not encode as scalar facts.

They remain in the durable reference and feedback record, with their
applicability stated explicitly rather than being approximated by a rule:

- `exact_integer_atom_closure`: export decimal quantities as exact integer atoms
  before a generic SUM; used by Q9, Q14, Q15, Q16 counts and other folds
  (feedback 0110, 0115, 0131).
- `join_elimination`: prove a PK/FK join is row-preserving and eliminate it in
  the flow plan (feedback 0112).
- `composite_join_key`: encode two dimension equalities into one ordered key,
  for example orderkey and nation (feedback 0125).
- `top_k_formatter_fold`: aggregate all groups in the kernel and apply exact
  top-k ordering in the formatter (feedback 0116, 0122).
- `anti_join_row_closure`: fold an anti-join or country/balance closure into a
  row-local flag while retaining raw mirrors for the independent SQL oracle
  (feedback 0130, 0131).
- `presence_closure_row_export`: fold correlated EXISTS/NOT EXISTS presence
  predicates into one probe row per qualifying base row and count exact row
  frequency per rare dimension key, retaining raw mirrors for the SQL oracle
  (feedback 0133).
- `nested_threshold_key_closure`: close a nested part filter and exact strict
  availability-versus-1994-quantity threshold into distinct supplier probe keys,
  then count Canadian members through a rare carried build and retain raw
  mirrors for the SQL oracle (feedback 0134).
- `per_part_argmin_winner_closure`: close the filtered part and European
  supplier minimum supplycost argmin including ties into deterministic winner
  keys, carry account-balance cents and packed rank fields, and apply the
  exact top-k formatter ordering while retaining raw mirrors for SQL (feedback
  0135).

## Diverse formal models

The admission and closure patterns are also modeled as bounded finite state
machines checked with `tla-ts` (the `tla` CLI, TLC2 revision `tla-ts`):

- [optimization-admission](models/optimization-admission/README.md): two
  divergent cases choose different patterns; mutations for a global winner and
  unmeasured promotion fail the named invariants.
- [q2-argmin-closure](models/q2-argmin-closure/README.md): per-part European
  argmin with tie preservation and top-100 output ordering for Q2; mutations
  dropping type/size filters, including non-Europe, picking max, dropping ties
  or breaking sort order fail `OutputExact`.
- [q16-distinct](models/q16-distinct/README.md): anti-join and distinct-pair
  closure for Q16; mutations for a bad supplier, duplicate pair counting and a
  dropped part filter fail the exactness invariants.
- [q20-threshold-closure](models/q20-threshold-closure/README.md): nested
  forest-part and exact strict quantity threshold closure for Q20; mutations
  dropping the forest filter, using `>=`, including 1995 quantities or dropping
  the Canada filter fail `OutputExact` or `ProbeKeysAreCanada`.
- [q21-late-closure](models/q21-late-closure/README.md): correlated
  EXISTS/NOT EXISTS late-delivery closure and supplier count for Q21; mutations
  dropping late-supplier uniqueness, supplier existence, nation filter or order
  status fail `LateClosureExact` or `SaudiOnlyProbe`.

These models are bounded projections, not proofs of machine code, file parsing
or production-scale performance. Their scope files map actions to source and
point at the real-code replay checks.
