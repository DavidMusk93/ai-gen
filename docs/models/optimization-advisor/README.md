# Optimization advisor model

A small learned model that takes a workload/hardware scenario and ranks generic
optimization levers for the hardware goals: keep the CPU pipeline full, keep
cache utilization high, and keep memory power low.

It is a data tool (`scripts/optimization_advisor.py`, Python) and is not part
of the measured engine or the paired receipt path.

## Model

- Six bilinear ridge heads: total execute benefit, compile benefit, and the
  scan, filter, join and group component benefits.
- A gated historical action prior trained on legacy candidate grids applies
  when a scenario has no full-chain profile (`profile_available=0`).
- Scenario features (23) are generic normalized facts: component time shares,
  compile share, routed host/lazy/raw/string fractions, row-count scale,
  per-component ns/row efficiency, profile availability and input-domain flags.
- Lever inputs are 22 capability attributes: `target_*`, `host_kernel`,
  `generated_codegen`, `simd`, `branchless`, `sparse_bitmap`, `lazy_defer`,
  `state_locality`, `memory_increase`, `compile_reduction`,
  `string_specialized`, `raw_domain`, `target_io`, `parallelism`, `prefetch`,
  `projection_pruning`, `domain_specialization`, `encoding_policy` and
  `reuse_cache`. A new lever is scored from its attributes without retraining.
- Lambda 100 is selected by leave-one-wave-out CV on training waves; `model.json`
  records weights, feature stats, action prior and head metadata.

## Training data and holdout

- 22 wave definitions in `waves.json`: 21 training waves (`w0148`..`w20`),
  with `w21` held out for the post-commit regression check.
- 4719 rows in `dataset.jsonl` cover six evidence sources:
  full-chain profile cases/components/suites, 968 `native-fullchain` receipt
  ratios, 28 paired A/B wave totals, 1032 legacy candidate-grid arms from 225
  receipt files across flow/join/parquet/codegen, curated negative trials and
  real post-model paired experiments in `real_trials.json`.
- `metrics.json` records head RMSE, LOWO CV, legacy leave-one-domain-out
  calibration and real-trial prediction errors.
- LOWO CV: top-1 lever 4/21 (19.0%), top-3 5/21 (23.8%), wave benefit MAE
  1.61 pp, correlation 0.49, component benefit R² 0.184.
- Legacy action prior: sign accuracy 0.81 and clipped MAE 20.5 pp over 1032
  candidate arms across four domains.

## Real iteration loop

`real_trials.json` records two model-guided experiments on a locally generated
SF1 raw TSV fixture (`dbgen 2.14.0`), with exact oracle verification and paired
alternating rounds on an idle core:

- Model recommendation `raw_string_predicate_fusion`: real q12 `-6.095%` and
  q19 `-14.248%` paired execution benefit (scan cost outweighed removed filter
  cost); lever marked `rejected`.
- Retrained next recommendation `host_conj_short_string_word`: real q12
  `-0.045%` (filter node +1.04%, below the 1% floor; q19 control noise
  ±3.7%); lever marked `below_floor`.
- After feeding both real trials back, real-trial prediction error narrowed
  from +7.2 pp / +15.9 pp on raw-string q12/q19 to 1.7 pp / 5.1 pp (lambda 100
  final model); the next recommendation is `shared_selection_filter` at +0.93%
  (below the 1% measurement floor).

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
  component benefit heads are learned from data.

## Boundaries

- The model is advisory: a recommendation is a hypothesis that still requires
  a paired exact-oracle measurement before promotion.
- The host used for local experiments is a shared 128-core Xeon; same-binary
  paired controls still show ±1-4% noise, so the 1% decision floor is preserved
  and small positive measurements are not promoted.
- The holdout wave `w21` is excluded from model fitting and metrics CV so
  `regression-w21.json` is a true temporal check; future waves should retrain
  and move the holdout forward.
- Rejected levers remain in `levers.json` with `recommend: false` and
  `status` so the ranking advances without erasing the evidence trail.
