---
id: "0221"
title: "W61: nonblocking populate for large raw mmap mappings"
status: done
priority: P1
area: [raw, mmap, page-fault, pipeline, io]
created: 2026-12-30
updated: 2026-12-30
target_gain: "Keep bulk PTE population for cached pages on large raw mappings while passing MAP_NONBLOCK so cold pages are not block-prefaulted ahead of the parse pipeline."
compat: "Mapping layout, guard page, slice offsets, fallback copy path and error handling unchanged; page-cache-warm files still bulk-populate PTEs, cold files fall back to demand faulting during the scan."
---

# W61: nonblocking populate for large raw mmap mappings

## Summary

- Linux man page technique: MAP_NONBLOCK is meaningful with MAP_POPULATE;
  file-backed mappings prefault only pages already in the page cache and do
  not block on I/O for missing pages.
- W59 populated every large raw mapping synchronously, which improved warm
  scans but serialized page-cache misses before parsing. W61 adds MAP_NONBLOCK
  to the >=512 MiB MAP_POPULATE mapping: warm pages still get bulk PTEs;
  cold pages fault lazily in the parse pipeline and overlap I/O with compute.
- SF10 q1 cold wall (page-cache evicted via POSIX_FADV_DONTNEED):
  base 14.63/16.34 s -> candidate 12.77/12.99 s, median ~16.9% faster.
- Warm SF10 CPU: q21 median 2851 -> 2761 ms (+3.16%); q1 median 2806 -> 2790
  ms (+0.57%, one host-load outlier 4480 ms excluded only from mean).
- Final binary SHA-256:
  9734593a4629e0bcfbdb78b6266288516d97c45901787caf794c1ab6700ea325.
- Changed executable C line covered 63 times (100% of changed executable line)
  with gcov over test_raw.

## Geometry

```text
+---------------------------+
| large raw mapping >=512M  |
+---------------------------+
              |
              v
+---------------------------+
| MAP_POPULATE|MAP_NONBLOCK |
+---------------------------+
              |
              v
+---------------------------+
| resident pages: bulk PTE  |
| missing pages: lazy fault |
+---------------------------+
```

## Evidence

| Check                            | Result                         |
| -------------------------------- | ------------------------------ |
| SF10 q1 cold wall                | 14.63/16.34 s -> 12.77/12.99 s |
| SF10 q21 warm CPU median         | 2851 -> 2761 ms (+3.16%)       |
| SF10 q1 warm CPU median          | 2806 -> 2790 ms (+0.57%)       |
| Changed executable line coverage | 100% (63 hits)                 |

## Decision log

| Research / observation                                           | Decision                                             |
| ---------------------------------------------------------------- | ---------------------------------------------------- |
| MAP_POPULATE consumes minor faults but blocks cold misses        | Combine with MAP_NONBLOCK for resident-only prefault |
| MADV_POPULATE_READ measured neutral vs MAP_POPULATE on warm host | Reject for this patch                                |
| MADV_WILLNEED builds no PTEs and measured neutral                | Reject for this patch                                |
| File THP unavailable (CONFIG_READ_ONLY_THP_FOR_FS unset)         | Keep existing mapping path                           |

## Verification gates

- make test, make test-filc, test_rel_kernel, lint-docs, lint-public,
  git diff --check, code-lint, mr-lint and nmem-lint.
- Changed executable line coverage 63 hits (100%) with gcov.

## Boundaries and next

- Same 512 MiB threshold; small files untouched; fallback path unchanged.
- Next: evaluate chunked MADV_POPULATE_READ window only if cold SF100 still
  shows page-fault sys overhead.
