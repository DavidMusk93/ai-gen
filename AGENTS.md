# AGENTS.md -- ai-gen

Repo-local contract. It extends the machine-wide rules; it never relaxes them.

## 1. Language and toolchain

| Rule             | Detail                                                                                                                             |
| ---------------- | ---------------------------------------------------------------------------------------------------------------------------------- |
| Pure C11         | The plan, the generator, the oracle, the harness and the auto-bench are C. No C++ translation unit, no wrapper "builder" language. |
| LLVM access      | `llvm-c/` only, through the jitkit lane (`jitkit_add_module`).                                                                     |
| Development gate | Fil-C 0.686 over every file that does not link LLVM: `make test-filc`.                                                             |
| Release          | Zig's bundled Clang: `make release`.                                                                                               |
| Data tools       | Python is allowed for corpus export and for `scripts/auto_plan.py`; it is not part of the measured path.                           |

## 2. Measurement contract

| Rule                          | Detail                                                                                                                                                                                                                                                                        |
| ----------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Oracle first                  | A kernel must match `aigen_reference_run`'s digest before any timer starts. A mismatch exits non-zero; it is not a tolerance question.                                                                                                                                        |
| Direction comes from receipts | Optimization decisions come from `aigen_autobench` + `scripts/auto_plan.py`. Do not pick a winner by reading the code or by preference.                                                                                                                                       |
| Auto-bench owns facts         | Workload features (rows, build/probe counts, groups, joined rows, predicates, flags) and hardware metrics (cycles, instructions, branch/cache misses, validity) belong in `include/aigen_autobench_metrics.h` and bench receipts; do not hand-collect them in ad hoc scripts. |
| Auto-plan owns models         | `scripts/auto_plan.py` normalizes hardware/workload facts, evaluates cost/cycle models and emits the next action (optimization candidate or `extend_coverage` from the TPC-H capability catalog). Never decide optimize-vs-extend from memory.                                |
| Predeclare the decision floor | The user authorized 1% for late-stage rounds on 2026-12-17. Declare it before new measurement with JOIN_GRID_MARGIN=1. Preserve historical margins; do not change relMAD or exactness to make a candidate win.                                                                |
| Verify the timed protocol     | Build/probe workers receive clear_on_count=0. Clear once after both barriers. Require timed_protocol_verified before auto-plan or DuckDB comparison; historical fused-clear timings predating feedback/0052 need remeasurement.                                               |
| Commit the artefacts          | `docs/receipts/autobench-*.json` and `autoplan-*.json` are part of the change that produced them.                                                                                                                                                                             |
| Isolate the lane              | One engine per candidate while measuring; the same binary measured 6.96 ms with 18 live engines and 6.29 ms with 4. Report the protocol, not just the number.                                                                                                                 |

## 3. Change discipline

| Rule                       | Detail                                                                                                                                                                  |
| -------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Feedback note per decision | A design change, a measurement or a rejected idea gets `feedback/NNNN-slug.md` with the evidence and a decision log. A rejected idea keeps its file and flips `status`. |
| Gates before commit        | `make test`, `make test-filc`, `make lint-docs`, `python3 scripts/check-public-tree.py`.                                                                                |
| Corpus is local            | Exports live in `.tmp/`; nothing generated from TPC-H is committed.                                                                                                     |
| Sizing                     | This machine is 4 vCPU with ~1 GiB headroom: keep datasets and candidate counts inside that, and say what was measured instead of assuming headroom.                    |

## 4. Where experience lives

| Layer            | What goes there                                                                                   |
| ---------------- | ------------------------------------------------------------------------------------------------- |
| `feedback/`      | why a decision was made, with the numbers                                                         |
| `docs/receipts/` | raw measurement artefacts (JSON) and host receipts                                                |
| nmem             | the durable, cross-session summary: decisions, the law a measurement established, the next target |
| this file        | rules that must hold for any agent working here                                                   |
