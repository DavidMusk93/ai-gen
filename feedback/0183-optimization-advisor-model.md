---
id: "0183"
title: "Optimization advisor: small learned model from committed wave profiles"
status: done
priority: P1
area: [optimization-loop, modeling, generalization, fair-duel]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Sediment optimization practice into a portable small model that takes a generic scenario and ranks levers for pipeline, cache and memory-power objectives; hold out W21 for a post-commit regression."
compat: "Adds Python data tooling and model artifacts under scripts/ and docs/models/optimization-advisor/; measured C path, oracle, receipts, policy and profile schema are unchanged."
---

# Optimization advisor model

## Summary

- The repeated wave loop produced 182 feedback notes, 24 committed full-chain
  profile suites and paired wave measurements. This note turns that practice
  into a reusable small model instead of keeping optimization judgment in
  ad-hoc scripts or human memory.
- `scripts/optimization_advisor.py` trains six bilinear ridge heads over
  generic scenario features and 15 lever capability attributes. Scenario
  inputs are a profile suite, a single profile case, or explicit features.
  Outputs rank generic levers and report predicted total/component gain plus
  pipeline, cache and memory-power objective scores.
- The training set is deterministic from committed artifacts:
  `waves.json` maps 22 historical waves (`w0148`..`w21`) to before/after
  profile suites, `levers.json` holds 30 generic lever definitions (25
  recommendable, 5 negative-evidence controls), `negative_trials.json` adds
  curated rejected experiments, and `dataset.jsonl` has 2682 rows.
- Model `model.json` excludes `w21` from fitting. LOWO CV on the 21 training
  waves gives top-1 lever 3/21 (14.3%), top-3 6/21 (28.6%), wave benefit MAE
  1.65 pp and correlation 0.51; component benefit R² is 0.15. The W21
  temporal regression is executed after the model commit and recorded in
  `regression-w21.json`.

## Model and data

| Artifact                                         | Role                                                                         |
| ------------------------------------------------ | ---------------------------------------------------------------------------- |
| `scripts/optimization_advisor.py`                | Deterministic dataset builder, trainer, predictor and regression CLI         |
| `docs/models/optimization-advisor/levers.json`   | Generic lever catalog, action attributes and objective proxies               |
| `docs/models/optimization-advisor/waves.json`    | Chronological wave-to-profile pairs and holdout declaration                  |
| `docs/models/optimization-advisor/dataset.jsonl` | 2682 scenario/lever/benefit rows from committed profiles and negative trials |
| `docs/models/optimization-advisor/model.json`    | Bilinear ridge weights, feature stats and head metadata                      |
| `docs/models/optimization-advisor/metrics.json`  | Train RMSE and LOWO CV metrics                                               |
| `docs/models/optimization-advisor/README.md`     | Input/output schema, usage and boundaries                                    |

## Verification gates

- `python3 scripts/optimization_advisor.py dataset` reproduces
  `dataset.jsonl`.
- `python3 scripts/optimization_advisor.py predict --scenario ...` returns
  ranked generic levers with objective scores.
- `python3 tests/test_optimization_advisor.py` covers metadata shape, feature
  extraction, implemented-lever exclusion and holdout regression smoke.
- `python3 scripts/check-public-tree.py`, `make lint-docs`, `make test`,
  `make test-filc`, `git diff --check` pass; CI gates pass on the PR.

## Boundaries

- Recommendations remain hypotheses; exact paired receipts are still required
  before promoting any source change.
- Profile targets are single-run measurements with real noise; the model is a
  coarse leaderboard advisor, not a replaceable oracle or policy decision.
- Objective scores are explicit linear proxies over lever attributes derived
  from historical lessons; latency and component gains are learned from data.
- Future waves should retrain and advance the holdout window; query names never
  enter model features or weights.
