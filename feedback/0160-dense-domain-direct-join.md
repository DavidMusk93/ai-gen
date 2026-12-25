---
id: "0160"
title: "Terminal-plan wave 1: build-dominant dense-domain direct-probe join and join_domain regime"
status: done
priority: P0
area: [fullchain, join, domain, routing, optimization-loop, fair-duel]
created: 2026-12-25
updated: 2026-12-25
target_gain: "Replace hash build/probe on build-dominant single integer/date join keys with direct dense-domain arrays and host copy, reducing q16 worst ratio while keeping exact oracle and no regression on probe-heavy joins."
compat: "Adds join-domain admission policy, direct host join path for inner/left/semi/anti with hash fallback, join_domain profile field and join_dense_domain_probed regime. Query semantics and same-input protocol unchanged."
---

# Wave 1: dense-domain direct join

## Summary

Following the terminal-state plan stored in nmem (`4f007d23-3e5f-42f0-b29f-f28281e2a664`),
wave 1 targets the build-dominant join bottleneck with data-derived key domains
instead of generic hash chains.

- `aigen_rel_policy_join_domain_admit` admits a dense domain only for
  single-column integer/date join keys when both sides have at least 1024 rows,
  `probe_rows <= build_rows`, span is at most 4M entries and
  `span <= 4 * build_rows + 4096`.
- `lane_join` tries a host C direct-domain join before JIT hash build/probe:
  scans build key min/max, allocates `heads/next` arrays, builds exact key
  buckets, probes with range check and copies output via inlined cell copy.
  It supports inner, left, semi and anti joins, selections, unmatched left rows,
  and falls back to the existing hash path when policy rejects or allocation
  fails.
- Profile JSON adds `join_domain`; framework facts add `join_domain_nodes`,
  `join_domain_rows`, `join_domain_present` and regime
  `join_dense_domain_probed`.

## Paired A/B and regression lesson

An initial unrestricted policy also admitted probe-heavy joins; q7 regressed
because host C copy over 3.6M matched rows was slower than specialized JIT copy:
q7 join9 42.2 -> 86.6 ms and join10 93.4 -> 140.3 ms.

Restricting direct domains to build-dominant joins (`probe_rows <= build_rows`)
removed that regression while keeping the q16 win.

Paired A/B old vs new after the restriction (oracle true, identical output hash):

| Query   | Old ms  | New ms  | New / old |
| ------- | ------: | ------: | --------: |
| q3 SF2  | 746.82  | 733.63  | 0.9823    |
| q5 SF2  | 798.18  | 787.89  | 0.9871    |
| q7 SF2  | 1004.64 | 991.11  | 0.9865    |
| q9 SF2  | 1234.99 | 1233.30 | 0.9986    |
| q12 SF2 | 702.25  | 700.76  | 0.9979    |
| q16 SF1 | 79.47   | 74.64   | 0.9393    |
| q16 SF2 | 135.23  | 125.43  | 0.9276    |
| q21 SF2 | 991.95  | 991.29  | 0.9993    |
| q22 SF2 | 93.33   | 92.45   | 0.9905    |

q16 join6 profile dropped from 20.0 -> 12.1 ms (SF2) and total profile from
111.5 -> 101.0 ms. A topn cached-key sort probe was measured, showed no gain,
and was reverted before delivery.

## Fresh full-chain receipts and terminal gap

- All 44 SF1/SF2 paired receipts are exact, eligible and quiet-verified in the
  range `0.140634-0.536392` of DuckDB time.
- q16 SF1 improves from 81.4 ms / 0.562564 to 76.3 ms / 0.536392.
- q16 SF2 improves from 139.3 ms / 0.492916 to 129.8 ms / 0.460235.
- SF2 profile suite has 22 cases, 0 failures; 5 join domain nodes in q8, q10,
  q14, q16, q22; `plan.json` global regimes include
  `join_dense_domain_probed`.
- Terminal criterion `worst <= 0.50` is not yet met: q16 SF1 remains the worst
  at 0.536392 (about 5 ms above the 0.50 line). Remaining waves: W2 cost-based
  predicate/host filter routing, W3 scan/string modeling, W4 compile budget and
  group/topn layout.

## Verification gates

- Local `make test`, framework 14 tests, remote `test_rel_kernel`, `test_rel`,
  and profile runner pass.
- `code-lint` changed files 0 findings; `md-lint` all docs/feedback/README
  pass; `check-public-tree.py` and `git diff --check` pass.
- Fil-C `make test-filc` passes via the `--filc-resource-dir=/opt/fil` wrapper.
- Fair receipts refreshed at the new repo digest; plan regenerated from fresh
  profile suite.

## Files

| Component                                                 | Role                                                        |
| --------------------------------------------------------- | ----------------------------------------------------------- |
| `include/aigen_rel_policy.h`, `src/aigen_rel_policy.c`    | Join domain admission policy                                |
| `src/aigen_rel_lane.c`                                    | Dense-domain direct join build/probe, inline copy, fallback |
| `include/aigen_rel_profile.h`, `src/aigen_rel_bench.c`    | `join_domain` profile field serialization                   |
| `scripts/fullchain_opt.py`, `tests/test_fullchain_opt.py` | Join domain facts, regime, tests                            |
| `tests/test_rel.c`                                        | Admission policy boundary tests                             |
| `docs/fullchain-optimization-framework.md`                | Join domain policy/regime documentation                     |
| `docs/native-fullchain.md`, `README.md`, `feedback/0157`  | Refreshed fair result tables and ranges                     |
