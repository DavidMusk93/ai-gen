# Optimization advisor model

A small learned model that takes a workload/hardware scenario and ranks generic
optimization levers for the hardware goals: keep the CPU pipeline full, keep
cache utilization high, and keep memory power low.

It is a data tool (`scripts/optimization_advisor.py`, Python) and is not part
of the measured engine or the paired receipt path.

## Model

- Six bilinear ridge heads: total execute benefit, compile benefit, and the
  scan, filter, join and group component benefits.
- Scenario features are generic normalized profile facts: component time
  shares, compile share, routed host/lazy/raw/string fractions, row-count scale
  and per-component ns/row efficiency.
- Lever inputs are 15 capability attributes (`target_*`, `host_kernel`,
  `simd`, `branchless`, `sparse_bitmap`, `lazy_defer`, `state_locality`,
  `memory_increase`, `compile_reduction`, `string_specialized`, `raw_domain`).
  A new lever can be scored from its attributes without retraining.
- Training uses committed `profile-suite.json` pairs under
  `docs/receipts/fullchain-opt-*` plus five curated negative trials; no query
  names enter the learned weights. Lambda 50 is fixed for compactness and
  verified by leave-one-wave-out CV on the training waves.

## Training data and holdout

- 22 wave definitions in `waves.json`: 21 training waves (`w0148`..`w20`),
  with `w21` held out for the post-commit regression check.
- 2682 rows in `dataset.jsonl` (suite/query/component scopes plus curated
  negative trials).
- `metrics.json` records train RMSE per head and LOWO CV metrics:
  top-1 lever 3/21 (14.3%), top-3 lever 6/21 (28.6%), wave benefit MAE
  1.65 pp, correlation 0.51, component benefit R² 0.15, and per-wave details.

- `regression-w21.json` records the post-commit holdout check: the actual
  lever ranks first; predicted total 2.26% vs paired A/B 0.22% (profile 0.60%)
  and predicted filter +12.88% vs actual +7.24%.

## Usage

```bash
# rank levers for a profile suite, profile case or feature JSON
python3 scripts/optimization_advisor.py predict \
  --scenario docs/receipts/fullchain-opt-hostbranchless-2026-12-28/profile-suite.json \
  --top 5 --rank-by balanced

# exclude levers already implemented in the caller's engine
python3 scripts/optimization_advisor.py predict --scenario scenario.json \
  --exclude-lever raw_simd_parse --exclude-lever host_range_filter

# post-commit temporal regression on the held-out wave
python3 scripts/optimization_advisor.py regress --wave w21

# rebuild the dataset or retrain (training uses numpy; inference is stdlib)
python3 scripts/optimization_advisor.py dataset
python3 scripts/optimization_advisor.py train --exclude-wave w21
```

Inputs and outputs:

- Scenario input: `features` directly, a `cases` profile suite, a profile
  case, or an optional `implemented_levers` list.
- Output fields: `predicted_gain_pct`, predicted component gains,
  `objective_scores` for `cpu_pipeline`, `cache_utilization` and `mem_power`,
  confidence, evidence links and ranked recommendations.

## Objective mapping

- `levers.json` stores a linear objective proxy over lever attributes.
- Pipeline favors host kernels, SIMD and branchless compaction.
- Cache favors compact/sparse/state-local levers and penalizes memory growth.
- Memory power favors locality/lazy/sparse and penalizes `memory_increase`.
- Proxies are explicit domain priors from decision history; latency and
  component benefit heads are learned from profile data.

## Boundaries

- The model is advisory: a recommendation is a hypothesis that still requires
  a paired exact-oracle measurement before promotion.
- The holdout wave `w21` is excluded from model fitting and metrics CV so
  `regression-w21.json` is a true temporal check; future waves should retrain
  and move the holdout forward.
- `dataset.jsonl` is derived from committed public profile suites, so
  `scripts/optimization_advisor.py dataset` reproduces it deterministically.
