---
id: "0184"
title: "Advisor v2: all-history training plus real model-guided measurement loop"
status: done
priority: P1
area: [optimization-loop, modeling, generalization, measurement]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Expand advisor training beyond full-chain profiles to the full committed optimization history, then run model recommendations through real paired experiments, feed measurements back, retrain and regress."
compat: "Model tooling and documentation only for the shipped engine; rejected source experiments were reverted. C measurement path, oracle, receipts, policy and profile schema remain at commit 624eaea."
---

# Advisor v2: all-history data and real iteration

## Summary

- The first advisor used only 22 full-chain profile wave pairs (2682 rows) and
  only had a post-hoc W21 comparison. This iteration imports the rest of the
  committed optimization history and runs real paired experiments selected by
  the model.
- Dataset grows to 4719 rows: 2682 full-chain profile rows, 968 normalized
  `native-fullchain` receipt-ratio transitions, 28 paired A/B wave labels, 1032
  legacy candidate-grid arms from 225 receipt files across flow/join/parquet/
  codegen, curated negative trials and real post-model trials.
- Model adds 5 generic scenario features (23 total: profile availability and
  input-domain flags), 7 action dimensions (22 total: IO, parallelism,
  prefetch, projection pruning, domain specialization, encoding policy, reuse)
  and a separate action prior trained on legacy candidate grids, gated to
  legacy/no-profile scenarios. Lambda is tuned to 100 on training-wave CV.
- Iteration 1: model recommended `raw_string_predicate_fusion`; a real raw
  fast-filter implementation was correct and exact, but paired SF1 A/B rejected
  it on q12 `-6.095%` and q19 `-14.248%` because scan parse cost outweighed
  the removed filter cost. Reverted and marked `rejected`.
- Iteration 2: retrained model recommended `host_conj_short_string_word`; real
  q12 A/B was `-0.045%` total (filter node +1.04%, below the 1% floor, with q19
  control noise ±3.7%). Reverted and marked `below_floor`.
- Final lambda-100 model: LOWO top-1 4/21 (19.0%), top-3 5/21 (23.8%), wave
  MAE 1.61 pp, correlation 0.49, component R² 0.184; legacy leave-one-domain
  sign accuracy 0.81; real raw-string prediction error narrowed from +7.2 pp /
  +15.9 pp to +1.7 pp / +5.1 pp. Next recommendation is
  `shared_selection_filter` at +0.93%, below the 1% floor.

## Data sources

| Source                                     | Rows                  | Evidence                                                   |
| ------------------------------------------ | --------------------- | ---------------------------------------------------------- |
| Full-chain profile cases/components/suites | 2682                  | `docs/receipts/fullchain-opt-*/profile-suite.json`         |
| Native receipt ratio transitions           | 968                   | `docs/receipts/native-fullchain-*/compare-rel-q*-sf*.json` |
| Paired A/B wave totals                     | 28                    | `feedback/0168`..`0182` embedded in `waves.json`           |
| Legacy candidate-grid arms                 | 1032                  | 225 receipt files under flow/join/parquet/codegen          |
| Curated negative trials                    | 6                     | `negative_trials.json`                                     |
| Real model-guided trials                   | 3 (plus 6 components) | `real_trials.json`                                         |

## Real measurement protocol

| Field       | Value                                                                                                  |
| ----------- | ------------------------------------------------------------------------------------------------------ |
| fixture     | TPC-H SF1 dbgen 2.14.0 raw TSV, q12/q19 projected columns                                              |
| host/core   | Intel Xeon Platinum 8336C, taskset core 31 idle-core scan                                              |
| protocol    | alternating paired, median of per-round ratios; 15 rounds raw fusion, 31 rounds word compare           |
| oracle      | `aigen_rel_bench` exact oracle verified every run                                                      |
| noise       | same-binary 21-round control q12 +0.73%, q19 -1.31% paired median; 1% floor preserved                  |
| local build | extracted Debian LLVM14 headers/runtime from local SDK for bench build; no repo source change retained |

## Iteration evidence

| Recommended lever             | Real result                                                | Decision                                       |
| ----------------------------- | ---------------------------------------------------------- | ---------------------------------------------- |
| `raw_string_predicate_fusion` | q12 `-6.095%`, q19 `-14.248%`; filter +90%, scan -27%/-43% | rejected and reverted                          |
| `host_conj_short_string_word` | q12 `-0.045%`; filter +1.04%; q19 control ±3.7% noise      | below 1% floor, reverted                       |
| `shared_selection_filter`     | predicted +0.93%                                           | next candidate, below 1% floor so not promoted |

## Post-commit W21 regression

- Run after commit `cc28062`: actual W21 lever `host_conj_vector_narrow_str`
  ranks 2nd in latency and balanced order among remaining levers, with
  predicted `+1.661%` vs paired A/B `+0.223%` and profile `+0.603%`.
- Total magnitude error narrows from 1.652 pp (v1) to 1.058 pp; filter
  component predicted `+12.126%` vs actual `+7.238%` (4.888 pp error vs
  5.64 pp in v1); artifact updated in `regression-w21.json`.
- Trade-off: v1 ranked W21 top-1; v2 trades one rank position for broader
  historical coverage, better magnitude/component calibration and a real
  feedback loop.

## Verification gates

- `python3 scripts/optimization_advisor.py dataset` reproduces 4719 rows.
- `python3 tests/test_optimization_advisor.py` covers artifact shape, feature
  extraction, implemented-lever exclusion, all six dataset sources, action
  prior, real-trial metrics and holdout regression smoke.
- `python3 scripts/check-public-tree.py`, `make lint-docs`, `make test`,
  `make test-filc` and CI gates pass; rejected C experiments left no source diff.

## Boundaries

- A model recommendation is still a hypothesis; exact paired measurement and
  the 1% floor decide promotion.
- Historical legacy rows are sparse in profile features and noisy in raw
  percentage space; they train the gated action prior and are reported
  separately by leave-one-domain-out sign accuracy rather than mixed into
  full-chain CV claims.
- The host is shared; small effect measurements remain noise-limited, and the
  next lever needs a quiet-host or larger-effect candidate before promotion.
