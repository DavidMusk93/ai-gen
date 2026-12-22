# Count phase and clear barrier

`CountPhase` covers all sixteen combinations of deferral, build, probe and
clear flags over three slots.

Build-only calls may report zero without table reads; probe, full,
count-only and explicit-clear calls retain counting. Both generated gate
shapes share that contract. `IgnoreClear` violates `ClearHonored`.

`ClearBarrier` models two builders and two probes over two owned keys. Clearing
requires every probe to finish. `EarlyClear` reproduces the old grid calling the
kernel with clear enabled during build and violates `ClearAfterProbe`.

```text
graph: flat
[build, clear disabled] -> [join every builder]
                                  |
                                  v
                       [probe, clear disabled]
                                  |
                                  v
                         [join every probe]
                                  |
                     untimed preflight digest audit
                                  |
                                  v
                       [one count-only clear]
                                  |
                                  v
                       [empty table for next run]
```

The first good models and relevant mutations run before implementation; good
reruns and source alignment follow. One early barrier mutation run had an
incompletely assigned variable due to operator precedence.

It was unverified, the assignment was parenthesized, and fresh
good/mutation/rerun evidence was collected. No incomplete run is called a
pass.

Real JIT tests check both gate shapes, count widths, aggregate strides,
epoch modes, scalar and batched probe, count-only, full-call and
explicit-clear paths. A deferred empty build returns without table buffers.

Removing clear from the phase predicate fails twelve cases. Re-enabling
early clear in the grid fails the timed protocol preflight.

The original old grid produced zero timed probe matches despite its
clear-disabled oracle pass succeeding.

The repaired grid first validates the whole result against the reference,
replays the timed protocol, checks the pre-clear table digest, then checks
the clear count and empty table.

The extra audit is outside timing; the single post-barrier clear remains
inside timing. Compact result gathering copies only the plan's aggregate
count.

Planner and comparison reject missing or failed timed protocol verification.

The models exclude hash chains, arithmetic, cross-window updates to repeated
keys and unbounded liveness. They do not prove every C instruction or thread
schedule.

Legacy build-only counting may still read foreign slots while other builders
run; the opt-in entry deferral removes those reads for that candidate.

The preflight canary catches protocol drift for the measured input, not all
possible concurrent defects. See feedback/0052 and feedback/0053.
