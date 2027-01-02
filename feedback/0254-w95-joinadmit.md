---
id: "0254"
title: "W95: admit host join probe for tiny builds and probes"
status: done
priority: P1
area: [join, host, jit, memory, fairness]
created: 2027-01-01
updated: 2027-01-01
target_gain: "Admit compiled host join probe for joins with at most 64 build rows or 4096 probe rows, avoiding lazy LLVM probe compilation on small high-match joins; v41-only fair improves q20 -4.92%, q21 -2.08%, q7 -2.07% and lowers memory."
compat: "Only compiled single-key host probes are admitted early when build_rows<=64 or in_rows<=4096; larger joins keep sample-based admission and JIT fallback; v41 12/12 and local 22/22 outputs exact."
---

# W95: admit host join probe for tiny builds and probes

## Summary

- Small high-match joins had compiled host probes but sample admission declined them, forcing lazy LLVM probe compilation for hundreds to tens of thousands of rows.
- W95 admits the host probe directly when build_rows<=64 or input_rows<=4096; larger joins keep sample-based admission.
- v41-only fair default single-thread 7 alternating rounds: q20 wall 162.8->154.8 ms (-4.92%) maxRSS 256.5->244.8 MB (-4.5%); q21 282.2->276.3 ms (-2.08%) maxRSS 395.5->383.2 MB (-3.1%); q7 275.2->269.5 ms (-2.07%); other queries neutral; exact 12/12 v41 + 22/22 local.
- Changed instrumented executable C lines: 2/2 (100.0%); verification only on v41 because local environment is unstable.

## Geometry

```text
+------------------------------+
| small build or probe join    |
+------------------------------+
               |
               v
+------------------------------+
| admit host probe directly    |
+------------------------------+
               |
               v
+------------------------------+
| skip lazy JIT compile        |
+------------------------------+
```

## Evidence

| Check                 | Result                    |
| --------------------- | ------------------------- |
| SF1 q20               | wall -4.92%, maxRSS -4.5% |
| SF1 q21               | wall -2.08%, maxRSS -3.1% |
| SF1 q7                | wall -2.07%               |
| Other queries         | neutral within noise      |
| Changed-line coverage | 2/2 (100.0%)              |

## Decision log

| Observation                                                      | Decision                                       |
| ---------------------------------------------------------------- | ---------------------------------------------- |
| Tiny high-match joins paid lazy JIT compile for hundreds of rows | Admit host probe directly below size threshold |
| Larger high-match shapes historically regressed host probe       | Keep sample admission for larger joins         |
| q20/q21 become fully host without lazy engine                    | Memory drops with engine removal               |

## Verification gates

- Verification ran only on v41; v41 make test and make test-lane passed.
- Existing host join fixtures cover both early admission and sample paths.
- lint-docs, lint-public, code-lint, mr-lint and nmem-lint passed.
- Fair receipt at docs/receipts/sf1-joinadmit-2027-01-01/fair-ab.json.

## Boundaries and next

- Early admission applies only when a host probe is compiled (single fixed-width key); filtered-build prefilter behavior is unchanged.
- Next: continue removing lazy JIT preparation from remaining small or string filter shapes and raw scan hot loops.
