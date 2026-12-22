# Optimization admission model

`OptimizationAdmission.tla` checks three bounded cases against two pattern
rules: a sparse case requires row-local predicate closure, a dense case
requires deferred group accumulation, and a no-lever case has no

applicable pattern and must extend coverage.

`OptimizationAdmission.cfg` explores all choices and passes `TypeOK`,
`PerCasePattern`, `NoUnmeasuredPromotion` and `DecisionOutcome` (32 distinct
states, 0 states left).

`OptimizationAdmission-global.cfg` forces one global pattern on every case
and violates `PerCasePattern`.

`OptimizationAdmission-unmeasured.cfg` allows promotion without measurement
and violates `NoUnmeasuredPromotion`. The positive configuration is rerun
after mutation checks.

```text
graph: flat
[bounded facts for sparse, dense and no-lever cases]
                    |
                    v
[declarative pattern rules: choose one per case]
                    |
                    v
[measure -> optimize | no lever -> extend coverage]
                    |
          [global or unmeasured mutation -> counterexample]
```

This is a hand-authored decision projection, not the complete financial or
machine state graph. It does not prove LLVM codegen, timing margins, exact
SQL answers, fairness or unbounded workloads.

`scope.json` maps each transition to `scripts/optimization_patterns.py`,
`scripts/auto_plan.py` and the pattern tests in `tests/test_auto_plan.py`.

The model was checked with `tla-ts` 0.0.24 (`tla` CLI, TLC2 rev `tla-ts`);
`tlc-results.txt` records normalized outcomes.

```sh
cd docs/models/optimization-admission
tla -config OptimizationAdmission.cfg OptimizationAdmission.tla
tla -config OptimizationAdmission-global.cfg OptimizationAdmission.tla
tla -config OptimizationAdmission-unmeasured.cfg OptimizationAdmission.tla
```
