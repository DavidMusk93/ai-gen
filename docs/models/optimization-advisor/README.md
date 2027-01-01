# Optimization advisor model

A small learned model that takes a workload/hardware scenario and ranks generic
optimization levers for the hardware goals: keep the CPU pipeline full, keep
cache utilization high, and keep memory power low.

It is a data tool (`scripts/optimization_advisor.py`, Python) and is not part
of the measured engine or the paired receipt path.

## Model

- Six bilinear ridge heads: total execute benefit, compile benefit, and the
  scan, filter, join and group component benefits.
- A gated historical action prior applies when a scenario has no full-chain
  profile (`profile_available=0`). It trains on 1032 legacy candidate-grid
  arms, 211 feedback-note rows from 77 notes and 16 fidx/pidx domain trials.
- Scenario features (30) cover component shares, compile share, routed
  host/lazy/raw/string fractions, row scale, ns/row efficiency, profile
  availability, input-domain flags and normalized index facts.
- Lever inputs are 28 capability attributes: targets and host/SIMD/branchless/
  bitmap/lazy/locality/compile/string/raw/IO/parallel/prefetch/projection/
  domain/encoding/reuse/capability-reuse plus index build/query, block-skip,
  index-encoding and layout dimensions. The catalog has 52 levers, including
  9 fidx/pidx levers, 4 capability-reuse bridge levers, the W27 cross-side
  predicate-pushdown lever and the W28 probe-key build-prefilter lever.
- `capabilities.json` records legacy join/flow/parquet capabilities alongside
  full-chain capabilities; `tests/test_capability_registry.py` requires every
  `reused_in_fullchain` claim to name a real consumer call and keeps
  `legacy_only` gaps explicit. Currently 2 capabilities are reused in the
  full chain: the flow buddy allocator as the single scan buffer pool, and the
  flow vector/DAG aggregate compiler through the tiled string-key group bridge
  (`src/aigen_rel_flow_bridge.c`); join sorted-merge/policy and parquet fused
  scan remain legacy-only.
- Lambda 100 is selected by leave-one-wave-out CV on training waves; `model.json`
  records weights, feature stats, action prior, feedback/domain rows and heads.

## Training data and holdout

- 22 wave definitions in `waves.json`: 21 training waves (`w0148`..`w20`),
  with `w21` held out for the post-commit regression check.
- 4952 rows in `dataset.jsonl` cover eight evidence sources: full-chain
  profile cases/components/suites, 968 `native-fullchain` receipt ratios,
  28 paired A/B totals, 1032 legacy candidate-grid arms from 225 receipt
  files, 211 feedback-note rows from 77 notes, 16 fidx/pidx domain trials, curated negative
  trials and 5 real post-model paired trials in `real_trials.json`.
- `metrics.json` records head RMSE, LOWO CV, legacy leave-one-domain-out,
  feedback leave-one-note-out and real-trial prediction errors.
- LOWO CV: top-1 4/21 (19.0%), top-3 5/21 (23.8%), wave MAE 1.594 pp,
  correlation 0.497, component R² 0.186.
- Legacy prior: sign accuracy 0.811, clipped MAE 17.06 pp; feedback prior:
  leave-one-note-out sign accuracy 0.697, MAE 13.07 pp.

## Real iteration loop

`real_trials.json` records paired SF1 raw-TSV experiments (`dbgen 2.14.0`),
exact-oracle verified, alternating rounds on an idle core:

- `raw_string_predicate_fusion`: q12 `-6.095%`, q19 `-14.248%`; rejected.
- `host_conj_short_string_word`: q12 `-0.045%` (filter node +1.04%, below 1%
  floor, q19 control noise ±3.7%); below floor.
- `raw_delimiter_avx2`: q12 `-3.587%`, q19 `-10.126%`; rejected.
- After feeding trials back, real-trial prediction error on raw-string
  q12/q19 narrowed from `+7.2 / +15.9 pp` to `1.59 / 4.76 pp`; next full-chain
  recommendation is `shared_selection_filter` at +0.93% (below floor).
- W26 flow vector/DAG aggregate bridge (feedback `0190`): q1 SF1 21-round
  paired execute `+14.79%`, group node `+41.24%`, compile `-35.64%`; net q1
  elapsed still `-14.47%` (`427.1 -> 365.3 ms`).
- W27 cross-side predicate pushdown (feedback `0191`): q7 SF1/SF2 11-round
  paired execute `+20.28% / +27.10%`, compile `-17.64% / -19.12%`, net elapsed
  `+16.18% / +24.67%`.
- W28 probe-key build prefilter (feedback `0192`): q9 SF1/SF2 11-round paired
  execute `+3.82% / +11.02%`, total elapsed `+5.19% / +9.12%`; q21 SF1/SF2
  execute `+13.44% / +13.55%`, total elapsed `+10.64% / +10.83%`.
- W29 run-local sorted group state and non-temporal dense prefetch (feedback
  `0193`): q21 SF1/SF2 11-round paired execute `+2.75% / +6.63%`, total
  elapsed `+4.10% / +6.85%`; q17 dense prefetch near-neutral on the shared
  host (`+0.40% / -0.62%`).
- W30 bounded-domain direct probes (feedback `0194`): q9 SF1/SF2 11-round
  paired execute `+6.69% / +10.53%`, total elapsed `+5.24% / +6.37%`; q3
  SF1/SF2 execute `+3.92% / +5.17%`, total elapsed `+6.92% / +6.70%`; q8 SF2
  execute `+1.92%`, total `+3.21%`, with q8 SF1 noisy (`-6.01%`) while the
  SF2 join8 node dropped `17.9 -> 9.4 ms`.
- W31 ordered streaming merge joins (feedback `0195`): q5 SF2 11-round paired
  execute `+12.98%`, total elapsed `+5.20%`; q10 SF2 execute `+16.71%`, total
  `+12.48%`; q7 SF2 execute `+24.91%`, total `+2.83%`; q12 SF2 execute
  `+4.65%`, total `+1.94%`; q3 SF2 execute `+2.59%`, total `+8.94%`.
- W32 ordered semi/anti merge (feedback `0196`): q4 SF1/SF2 11-round paired
  execute `+3.07% / +15.63%`, total elapsed `+5.11% / +14.48%`; join4 node
  samples `22.5 -> 8.0 ms` SF1 and `56.8 -> 16.5 ms` SF2.
- W33 runtime join-key scan filter (feedback `0197`): q4 SF1/SF2 11-round
  paired execute `+29.62% / +28.02%`, total `+28.84% / +27.08%`; q8 SF2
  execute `+12.68%`, total `+8.91%`; q9 SF2 execute `+4.96%`, total `+6.04%`.
- W34 runtime bitmap skew guard (feedback `0198`): q7 SF1/SF2 11-round
  paired execute `+25.42% / +23.96%`, total `+23.72% / +21.89%`; q3 SF1
  guard execute `+3.40%`, total `+4.48%`.
- W35 runtime bitmap build floor (feedback `0199`): q18 SF1/SF2 11-round
  paired execute `+12.86% / +11.64%`, total `+21.26% / +12.33%`; tiny
  57-row filtered build now prefilters 1.5M orders scan.
- W36 q17 join-before-group (feedback `0200`): q17 SF1/SF2 11-round
  paired execute `+50.76% / +53.73%`, total `+45.43% / +52.18%`; single-
  consumer chain scan now attaches the runtime bitmap before grouping.
- W37 q21 early F-order join (feedback `0201`): q21 SF1/SF2 11-round
  paired execute `+2.18% / +6.08%`, total `+4.73% / +6.72%`; sorted merge
  join filters lineitem before both groups.
- W38 group having fusion (feedback `0202`): q18 11-round paired
  execute SF1 `+5.68%` (SF2 noisy neutral); sorted sum group emits only 57
  passing groups instead of 1.5M intermediate rows.

## fidx/pidx next round

- `fidx-pidx.md` specifies the cross-repo reuse plan.
- Reuse exact-oracle paired protocol, normalized profile facts, advisor scoring
  and feedback/receipt sediment; never compare indexed vs unindexed.
- Sample scenarios: `scenarios/fidx.json` and `scenarios/pidx.json`.

```bash
python3 scripts/optimization_advisor.py predict \
  --scenario docs/models/optimization-advisor/scenarios/pidx.json --top 5
```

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
  case, an index-domain JSON object, or an optional `implemented_levers` list.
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
- Feedback rows are derived weak supervision from prose and are evaluated
  separately with leave-one-note-out metrics; they are not receipts.
- The local experiment host is shared; same-binary paired controls show
  ±1-4% noise, so the predeclared 1% floor is preserved.
- The holdout wave `w21` is excluded from fitting and CV so
  `regression-w21.json` remains a temporal check.
- Rejected levers remain in `levers.json` with `recommend: false` and `status`.
## Heuristic-ridge + explicit-rule refresh (2027-01-01)

Following the nmem heuristic-learning practice records, the advisory model was
refreshed with receipts-first supervision and pure-code rule discipline:

- Explicit features and deterministic artifacts; closed-form bilinear ridge
  weights stay (lambda 100 from LOWO CV), weak feedback stays separate from
  paired receipts.
- Rebuilt dataset.jsonl and retrained model.json/metrics.json with new
  verified wave feedback through W88: 4952 rows, 211 feedback rows from 77
  notes. LOWO top-1 stays 19.0% with MAE 1.594 pp, legacy sign accuracy 0.811,
  and feedback leave-one-note-out sign accuracy 0.697.
- Transfer checklist from nmem: archive baseline model/metrics before retrain,
  train deterministically with a reproducibility check, prefer explicit
  structural fast-paths/vetoes where they dominate learned scores, ablate each
  rule, and ship golden regression tests; compare held-out accuracy, artifact
  size and inference latency.
- Next model step: promote dominant structural gates into a pure-code rule
  layer returning (label, confidence, margin, reason) with golden fixtures;
  paired A/B exact-oracle measurement remains the promotion gate.
