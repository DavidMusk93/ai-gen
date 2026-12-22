# Single-pass build buffers

The bounded model checks `TypeOK`, `BufferBound`, `Ownership`, `ExactlyOnce`
and `TailComplete`. One worker scans seven rows, two buckets hold at most
two row identities, and full and EOF buffers share a drain.

A foreign key and a filtered row exercise admission. The implementation
scales the same mechanism to 16 buckets of eight keys plus original rows per
worker: 2,176 stack bytes.

```text
graph: flat
[filter + slot-range owner] -> [append key and original row]
                                         |
                          full ----------+------ EOF
                           |                      |
                           v                      v
                       [shared drain: insert and carry original row]
                                         |
                               [reset active count]
                                         |
                             [scan next / next tail]
                                         |
                              [all tails -> probe]
```

The original correct configuration passes before implementation. `DropTail`
bypasses EOF drain and fails `TailComplete`; the correct rerun passes.
Source alignment runs again after code and tests.

Each archived receipt hashes its actual staged model, config and source;
historical evidence is not rewritten.

The real JIT regression shuffles rows and varies carried columns. Its
buffered view ends at row 2,999, filling the final bucket while another
owned bucket has seven pending rows.

This covers full, partial and empty buffers, two/four slot owners, both
aggregate strides, build/probe phases and fused clear. A test-only zero
tail-loop bound fails four cases; the unchanged correct kernel passes.

The mutation patch and both raw logs are retained here.

This is finite safety evidence. Hash-chain implementation, full-table
behavior, duplicate-key aggregation, thread scheduling, floating point and
unbounded liveness are outside the model.

The real exactness oracle and existing join model cover additional paths
separately. ASAN/UBSAN instrument the C generator and harness; dynamically
emitted machine code is not sanitizer-instrumented.

The measured buffer candidate is retained but not advanced. See feedback/0050
and the public grid, planner, perf and model receipts under docs/receipts.
