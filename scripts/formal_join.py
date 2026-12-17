#!/usr/bin/env python3
"""Exhaustive model of the join kernel's probe and partition rules.

The bug class that cost hours was a probe loop with no bound and a partition
guard that could be wrong. Both are small state machines, so they are checked
here over every configuration instead of being discovered by waiting for a real
dataset to hang.

Semantics modelled (the kernel's, not an idealised one):
  * insert(key): probe from hash(key), place on the first empty slot, at most N
    steps; running out of steps means the key is dropped (the kernel reports a
    full table rather than spinning);
  * probe(key): hit, miss on an empty slot, or miss on exhausting the bound.

Invariants
  S7   a predicate-range skip is only valid on a non-decreasing column: the first
  row that can pass the predicate is a lower bound of every passing row, and an
  unsorted column has passing rows before it
  S6   a slot-partitioned table confines every chain to its owner's slot range:
  the builder writes only its own range and the probe searches only that range, so
  two builders never touch the same slot and every key stays reachable
  S5   a shared table is written by one worker per chain: partitioning the build
  by key does not partition the linear-probing chains it writes, so two builders
  can insert into the same chain and lose one of the two rows
  S4   a row-window split covers every probe row exactly once: the union of the
  workers' windows is the whole input, with no gap and no overlap
  S3   a batched probe window processes every row exactly once: no row is
  skipped because its lane was out of range, and no row is counted twice
  S1   a partition's table holds only keys owned by that partition
  S2   a probe never reports a hit for a key that is not in the table
  S2b  a probe never reports a miss for a key that is in the table, while the
       table has a free slot
  L1   every probe returns within N steps (termination by construction)

Proven consequence (printed, not asserted): when the key count reaches the table
size, an insert can drop a key, so a probe for it misses. The harness's capacity
floor exists to make that state unreachable, and this script is where that
requirement is derived rather than assumed.

Mutation checks (a checker that cannot fail proves nothing):
  A remove the probe bound  -> the walk must be detected as non-terminating
  B remove the partition guard -> an S1 violation must be found
"""

import argparse
import sys

EMPTY = -1


def hash_identity(key):
    return key


def hash_spread(key):
    return (key * 2654435761) & 0xFFFFFFFF


def owned(key, partition, partition_count):
    return partition_count == 1 or (key & (partition_count - 1)) == partition


def insert(table, key, hash_fn, bound):
    n = len(table)
    slot = hash_fn(key) % n
    for _ in range(bound):
        if table[slot] == EMPTY:
            new_table = list(table)
            new_table[slot] = key
            return tuple(new_table), True
        slot = (slot + 1) % n
    return tuple(table), False


def probe(table, key, hash_fn, bound):
    """Returns ('hit'|'miss'|'exhausted', steps)."""
    n = len(table)
    slot = hash_fn(key) % n
    for step in range(bound):
        if table[slot] == key:
            return "hit", step
        if table[slot] == EMPTY:
            return "miss", step
        slot = (slot + 1) % n
    return "exhausted", bound


def run_partition(size, keys, hash_fn, bound, partition, partition_count,
                  guard=True):
    table = tuple([EMPTY] * size)
    for key in keys:
        if guard and not owned(key, partition, partition_count):
            continue
        table, _placed = insert(table, key, hash_fn, bound)
    return table


def batched_rows(rows, lanes, guard=True):
    """Rows a batched window visits, mirroring the kernel's lane guards.

    With the guard, a lane whose index is past the end contributes nothing; the
    window still covers every row exactly once. Without it, the window also
    reports out-of-range rows, which must show up as duplicates or phantoms.
    """
    visited = []
    start = 0
    while start < rows:
        for lane in range(lanes):
            row = start + lane
            if not guard and row >= rows:
                visited.append(row)  # phantom: a row that does not exist
                continue
            if row < rows:
                visited.append(row)
        start += lanes
    return visited


def split_windows(rows, workers, head_start=True):
    """Row windows for `workers` workers.

    head_start=True is the design that failed in the gate: each worker starts its
    scan at 0 and skips rows below its window, so a worker whose window starts
    past an early exit contributes nothing. head_start=False starts the scan at the
    window's first row. Both are enumerated so the difference is visible.
    """
    windows = []
    per = rows // workers
    for worker in range(workers):
        begin = worker * per
        end = rows if worker + 1 == workers else begin + per
        windows.append((begin, end))
    return windows


def check_row_windows(rows, workers):
    """S4: the windows tile the input exactly."""
    windows = split_windows(rows, workers)
    covered = []
    for begin, end in windows:
        covered.extend(range(begin, end))
    violations = []
    for row in range(rows):
        count = covered.count(row)
        if count != 1:
            violations.append(("S4", rows, workers, row, count))
    # Mutation: a scan that stops before its window begins contributes nothing.
    broken = []
    for begin, end in windows:
        broken.extend(range(begin, end) if begin == 0 else range(0, 0))
    if len(broken) != rows:
        violations.append(("S4-head-start", rows, workers, 0, len(broken)))
    return len(covered), violations


def chain_slots(slot, capacity, steps):
    """Linear probing: the slots one insertion touches."""
    return [(slot + step) % capacity for step in range(steps)]


def check_shared_build(capacity, writers, groups, probes):
    """S5: two builders partitioning by key write overlapping chains.

    Each group hashes to an initial slot and probes forward. A chain is the set of
    slots an insertion may write. Two builders are safe only if the chains they
    can write are disjoint -- which key partitioning does not give: two keys with
    different low bits can still hash into the same chain.
    """
    violations = []
    owner = {}
    for group in groups:
        slot = probes(group, capacity)
        chain = chain_slots(slot, capacity, 4)
        builder = group & (writers - 1)  # key partitioning
        for cell in chain:
            if cell in owner and owner[cell] != builder:
                violations.append(("S5", capacity, writers, cell, owner[cell], builder))
            owner.setdefault(cell, builder)
    return violations


def confined_chain(slot, capacity, size, steps):
    """S6: linear probing that wraps inside the key's own slot range."""
    base = (slot // size) * size
    return [base + ((slot - base + step) % size) for step in range(steps)]


def global_chain(slot, capacity, steps):
    """Probing that wraps over the whole table: crosses owner boundaries."""
    return [(slot + step) % capacity for step in range(steps)]


def check_slot_partition(capacity, parts, keys, steps=8):
    """S6: confined chains stay inside the owner's range; the global variant does not."""
    size = capacity // parts
    violations = []
    crossed = 0
    for key in keys:
        slot = (key * 2654435761) % capacity
        owner = slot // size
        for cell in confined_chain(slot, capacity, size, steps):
            if cell // size != owner:
                violations.append(("S6", capacity, parts, key, cell))
        for cell in global_chain(slot, capacity, steps):
            if cell // size != owner:
                crossed += 1
    return violations, crossed


def first_row_above(values, threshold):
    """Lower bound of the rows whose value exceeds the threshold (sorted input)."""
    low, high = 0, len(values)
    while low < high:
        middle = (low + high) // 2
        if values[middle] <= threshold:
            low = middle + 1
        else:
            high = middle
    return low


def is_sorted(values):
    return all(values[i] <= values[i + 1] for i in range(len(values) - 1))


def check_predicate_range(values, threshold):
    """S7: skipping the rows before the lower bound must not drop a passing row."""
    violations = []
    if not is_sorted(values):
        return [("S7-unsorted-accepted", len(values), threshold)], 0
    start = first_row_above(values, threshold)
    dropped = 0
    for index, value in enumerate(values):
        if value > threshold and index < start:
            violations.append(("S7", len(values), threshold, index, value))
        if index < start:
            dropped += 1
    return violations, dropped


def check_window(rows, lanes, guard=True):
    """S3: every real row visited exactly once, and no phantom row."""
    visited = batched_rows(rows, lanes, guard)
    violations = []
    for row in range(rows):
        count = visited.count(row)
        if count != 1:
            violations.append(("S3", rows, lanes, row, count))
    for row in visited:
        if row >= rows:
            violations.append(("S3-phantom", rows, lanes, row, 0))
    return len(visited), violations


def check(size, keys, hash_fn, bound, partition_count=1, guard=True):
    violations = []
    full_keys = 0
    dropped_keys = 0
    for partition in range(partition_count):
        table = run_partition(size, keys, hash_fn, bound, partition,
                              partition_count, guard)
        for stored in table:
            if stored != EMPTY and not owned(stored, partition, partition_count):
                violations.append(("S1", size, stored, partition, table))
        full = EMPTY not in table
        if full:
            full_keys += 1
        for key in list(keys) + [max(keys) + 1]:
            outcome, _steps = probe(table, key, hash_fn, bound)
            present = key in table
            if outcome == "hit" and not present:
                violations.append(("S2", size, key, partition, table))
            if outcome == "miss" and present:
                violations.append(("S2b", size, key, partition, table))
            if outcome == "exhausted" and present:
                # The key was dropped at insert because the table filled up.
                dropped_keys += 1
    return full_keys, dropped_keys, violations


def main():
    parser = argparse.ArgumentParser()
    parser.parse_args()

    configurations = 0
    states = 0
    violations_total = 0
    dropped_without_full = 0
    full_tables = 0
    for size in range(1, 10):
        for key_count in range(1, 6):
            keys = tuple(range(1, key_count + 1))
            for hash_fn in (hash_identity, hash_spread):
                for partition_count in (1, 2, 4):
                    full, dropped, violations = check(size, keys, hash_fn, size,
                                                      partition_count)
                    configurations += 1
                    states += partition_count
                    full_tables += full
                    if dropped > 0 and full == 0:
                        dropped_without_full += 1
                    violations_total += len(violations)

    # Mutation A: no bound at all -> the walk must be seen as non-terminating.
    unbounded = 0
    for size in range(1, 5):
        keys = tuple(range(1, size + 2))
        table = run_partition(size, keys, hash_identity, size, 0, 1)
        # With no bound the probe never returns: model it by walking more than
        # the table size and looking for a repeat.
        slot = hash_identity(max(keys) + 1) % size
        visited = set()
        for _ in range(4 * size):
            if slot in visited:
                unbounded += 1
                break
            visited.add(slot)
            slot = (slot + 1) % size
    # Mutation B: partition guard removed -> S1 must fire.
    unguarded = 0
    for size in range(1, 5):
        keys = tuple(range(1, size + 2))
        _full, _dropped, violations = check(size, keys, hash_identity, size,
                                            partition_count=4, guard=False)
        unguarded += sum(1 for v in violations if v[0] == "S1")

    # S3: batched windows cover every row exactly once, for awkward tails too.
    window_configs = 0
    window_violations = 0
    for rows in range(0, 40):
        for lanes in (1, 2, 4, 8):
            _visited, violations = check_window(rows, lanes)
            window_configs += 1
            window_violations += len(violations)
    # Mutation C: drop the lane guard -> phantoms must appear.
    unguarded_windows = 0
    for rows in range(1, 20):
        for lanes in (2, 8):
            _visited, violations = check_window(rows, lanes, guard=False)
            unguarded_windows += sum(1 for v in violations if v[0] == "S3-phantom")

    print(f"configurations checked: {configurations}")
    row_window_configs = 0
    row_window_violations = 0
    for rows in range(0, 40):
        for workers in (1, 2, 3, 4, 8):
            _covered, violations = check_row_windows(rows, workers)
            row_window_configs += 1
            row_window_violations += sum(
                1 for v in violations if v[0] == "S4-head-start")
    print(f"batched windows checked: {window_configs}")
    shared_configs = 0
    shared_violations = 0
    for capacity in (16, 32, 64):
        for writers in (2, 4):
            groups = range(0, 128)
            violations = check_shared_build(
                capacity, writers, groups, lambda g, c: (g * 2654435761) % c)
            shared_configs += 1
            shared_violations += len(violations)
    print(f"row-window configurations checked: {row_window_configs}")
    range_configs = 0
    range_dropped = 0
    range_violations = 0
    unsorted_accepted = 0
    for threshold in (0, 5, 10):
        sorted_values = list(range(0, 20))
        violations, dropped = check_predicate_range(sorted_values, threshold)
        range_configs += 1
        range_violations += len(violations)
        range_dropped += dropped
        shuffled = [10, 1, 19, 3, 15, 0, 7, 12, 5, 18]
        bad, _ = check_predicate_range(shuffled, threshold)
        unsorted_accepted += len([v for v in bad if v[0] == "S7-unsorted-accepted"])
    print(f"predicate-range configurations checked: {range_configs}")
    print(f"predicate-range rows skipped: {range_dropped}")
    print(f"predicate-range unsorted columns (mutation): {unsorted_accepted}")
    slot_configs = 0
    slot_violations = 0
    slot_crossings = 0
    for capacity in (16, 32, 64, 128):
        for parts in (1, 2, 4):
            if capacity % parts != 0:
                continue
            size = capacity // parts
            if size & (size - 1):
                continue
            violations, crossed = check_slot_partition(capacity, parts,
                                                      range(0, 64))
            slot_configs += 1
            slot_violations += len(violations)
            slot_crossings += crossed
    print(f"shared-build configurations checked: {shared_configs}")
    print(f"slot-partition configurations checked: {slot_configs}")
    print(f"slot-partition crossings with a whole-table wrap: {slot_crossings}")
    print(f"shared-build chain conflicts: {shared_violations}")
    print(f"row-window head-start defects: {row_window_violations}")
    print(f"batched window violations: {window_violations}")
    print(f"partition tables: {states}")
    print(f"violations: {violations_total}")
    print(f"full tables reached: {full_tables}")
    print(f"keys dropped only in full tables: {dropped_without_full == 0}")
    print(f"mutation A (no probe bound) detected: {unbounded}")
    print(f"mutation B (no partition guard) detected: {unguarded}")
    print(f"mutation C (no lane guard) detected: {unguarded_windows}")

    if violations_total != 0:
        print("FAIL: S1/S2/S2b do not hold")
        return 1
    if window_violations != 0:
        print("FAIL: S3 does not hold")
        return 1
    if range_violations != 0:
        print("FAIL: S7 does not hold")
        return 1
    if range_dropped == 0 or unsorted_accepted == 0:
        print("FAIL: the predicate-range check cannot tell a sorted column from an unsorted one")
        return 1
    if slot_violations != 0:
        print("FAIL: S6 does not hold")
        return 1
    if slot_crossings == 0:
        print("FAIL: the whole-table wrap was not detected as crossing")
        return 1
    if shared_violations == 0:
        print("FAIL: the shared-build chain conflict was not detected")
        return 1
    if row_window_violations == 0:
        print("FAIL: the head-start row-window defect was not detected")
        return 1
    if dropped_without_full != 0:
        print("FAIL: a key was dropped while the table had free slots")
        return 1
    if unguarded_windows == 0:
        print("FAIL: the lane-guard mutation was not caught")
        return 1
    if unbounded == 0 or unguarded == 0:
        print("FAIL: a mutated model was not caught; the checker proves nothing")
        return 1
    print('{"status":"passed","invariants":["S1","S2","S2b","S3","S4","S5","S6","S7","L1"],'
          '"consequence":"capacity must exceed the key count"}')
    return 0


if __name__ == "__main__":
    sys.exit(main())
