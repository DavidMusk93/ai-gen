---
id: "0185"
title: "Advisor v3: train feedback notes and add fidx/pidx domain bridge"
status: done
priority: P1
area: [optimization-loop, modeling, feedback, fidx, pidx, generalization]
created: 2026-12-28
updated: 2026-12-28
target_gain: "Train the advisor on feedback-note evidence, keep iterating real measurements, and make the model/advisor contract usable for fidx and pidx next."
compat: "Python advisor/model/docs only; rejected AVX2 C experiment reverted. Engine source, oracle, receipts and policy remain unchanged at e467eb9."
---

# Advisor v3: feedback training and fidx/pidx bridge

## Summary

- `extract_feedback_rows` now parses committed feedback notes into 167
  derived rows from 62 notes (explicit ms arrows, two-time table comparisons,
  performance-word percentages, capped four strongest per note/lever), with
  W21 holdout and advisor self-notes excluded.
- Feedback rows train the gated historical action prior together with 1032
  legacy candidate arms and 16 cross-domain trials. Leave-one-note-out feedback
  sign accuracy is 0.665 and MAE 13.96 pp (legacy-only prior: 0.635 / 14.49);
  legacy leave-one-domain-out MAE improves from 20.49 to 17.12 pp.
- Model feature/action space grows for next targets: 30 scenario features
  (adding fidx/pidx domain flags and five normalized index facts) and 27 action
  dimensions (index build/query, block skip, index encoding/layout). Nine index
  levers are in the catalog; recommendation is domain-filtered for fidx/pidx.
- Added a third real exploratory scan trial (runtime AVX2 delimiter scan) and
  rejected it: q12 `-3.587%`, q19 `-10.126%` paired median; source reverted.
  The model now encodes this negative result; real-trial prediction errors on
  raw-string q12/q19 are 1.59 / 4.76 pp.
- Final LOWO: top-1 4/21 (19.0%), top-3 5/21 (23.8%), wave MAE 1.594 pp,
  correlation 0.497, component R² 0.186; 4908 total rows.
- `fidx-pidx.md` specifies the next external round: reuse exact-oracle paired
  protocol, normalized profile schema, advisor and feedback discipline for
  fidx/pidx; never compare indexed vs unindexed unfairly.

## Data and model delta

| Artifact                                              | Delta                                                                           |
| ----------------------------------------------------- | ------------------------------------------------------------------------------- |
| `scripts/optimization_advisor.py`                     | Feedback extractor/CV, domain trials, index scenario features, domain filtering |
| `docs/models/optimization-advisor/feedback_note` rows | 167 rows from 62 feedback notes                                                 |
| `docs/models/optimization-advisor/domain_trials.json` | 16 fidx/pidx measured domain rows                                               |
| `docs/models/optimization-advisor/real_trials.json`   | 5 trials incl. rejected AVX2 q12/q19                                            |
| `docs/models/optimization-advisor/levers.json`        | 45 levers incl. 9 fidx/pidx levers                                              |
| `docs/models/optimization-advisor/fidx-pidx.md`       | Reuse plan and next-round protocol                                              |

## Post-commit W21 regression

- Run after commit `f18eaa6`: actual W21 lever ranks 2nd latency/balanced;
  predicted `+1.736%` vs paired A/B `+0.223%` / profile `+0.603%` (1.133 pp
  error); filter component error 4.835 pp.
- Sample domain predictions: fidx `fidx_prefix_dictionary_cache` `+17.7%`,
  `fidx_block_aligned_hash` `+15.2%`; pidx `pidx_posting_stream_split`
  `+17.6%`, `pidx_dictionary_frontcode` `+17.5%`, `pidx_builder_memory` `+11.7%`.
- These index scores are prior hypotheses from imported receipts/fixture
  evidence, not measured fidx/pidx wins; the next paired rounds in
  `fidx-pidx.md` are the proof gate.

## Verification gates

- `python3 tests/test_optimization_advisor.py` covers feedback/domain source
  counts, feedback CV, domain-filtered fidx/pidx ranking and W21 regression.
- `make test`, `make test-filc`, `make lint-docs`,
  `python3 scripts/check-public-tree.py` and CI gates pass; rejected C source
  experiments leave no diff.

## Boundaries

- Feedback extraction is derived weak supervision from prose; rows carry low
  weight and are evaluated with leave-one-note-out sign accuracy, not claimed
  as exact receipts.
- Index levers are currently scored from imported domain trials and shared
  action attributes; actual fidx/pidx optimizations still require paired
  oracle-gated measurement before promotion.
- No engine speedup shipped this round: the three tested real candidates were
  rejected; the model's demonstrated value is ranking, calibration and
  rejecting over-optimistic candidates with real data.
