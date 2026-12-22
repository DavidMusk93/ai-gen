# Flow buddy allocator

The finite buddy model has one serialized arena of four units, orders zero
through two, and three fresh lease generations.

`Buddy.cfg` checks that free and live blocks partition the arena without
overlap, stay aligned and charged, coalesce adjacent buddies, and reject
stale lease copies.

The allocation path splits a larger free block into the requested left block
and right buddy remainders; release merges equal-order buddies only.
`Destroy` is enabled only after every live lease has been released.

`Buddy-stale-mutation.cfg` disables the generation guard and must violate
`NoStaleRelease`. `Buddy-drop-remainder-mutation.cfg` skips the split
remainder blocks and must violate `ExactPartition`.

The good configuration is rerun afterward. The C unit gate exercises
split/merge reuse, nonadjacent fragmentation, stale leases, live-safe
destroy, 64-byte alignment and 4,000 mixed lifetimes.

```text
graph: flat
[one bounded buddy arena: capacity 4, orders 0..2, generation checked]
                                  |
                [acquire split / release coalesce]
                                  |
           [lease: owner + leaf + generation + capacity]
                                  |
          [generation or remainder mutation -> counterexample]
```

This is a bounded model projection, not the byte-level free-list encoding,
libc backing behavior, mmap page faults or performance.

The allocator mechanism tests establish ownership and partition correctness;
they do not claim a speedup over libc or another allocator.
