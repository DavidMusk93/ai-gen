--------------------------- MODULE Buddy ---------------------------
EXTENDS Naturals, FiniteSets

CONSTANTS CheckGeneration, DropRemainder

Orders == 0..2
Capacity == 4
MaxGeneration == 3
Pow2(order) == 2^order
Block(offset, order) == [offset |-> offset, order |-> order]
Atoms(b) == {b.offset + i : i \in 0..(Pow2(b.order) - 1)}
ReservedAtoms == 0..(Capacity - 1)
BuddyOf(b) == IF ((b.offset \div Pow2(b.order)) % 2) = 0
              THEN Block(b.offset + Pow2(b.order), b.order)
              ELSE Block(b.offset - Pow2(b.order), b.order)
ParentOf(b) == IF b.order < 2
               THEN Block(b.offset - (b.offset % Pow2(b.order + 1)), b.order + 1)
               ELSE b
Remainder(b, order) == IF DropRemainder
                       THEN {}
                       ELSE {Block(b.offset + Pow2(k), k) : k \in order..(b.order - 1)}

RECURSIVE Coalesce(_, _)
Coalesce(free_set, b) ==
    IF b.order < 2 /\ BuddyOf(b) \in free_set
    THEN Coalesce((free_set \ {b, BuddyOf(b)}) \cup {ParentOf(b)}, ParentOf(b))
    ELSE free_set

VARIABLES free, live, issued, generation, used, peak, staleReleased, alive, last
vars == <<free, live, issued, generation, used, peak, staleReleased, alive, last>>

FreeAtoms == UNION {Atoms(b): b \in free}
LiveAtoms == UNION {Atoms(b): b \in live}
Candidates(order) == {b \in free: b.order >= order}

Init ==
    /\ free = {Block(0, 2)}
    /\ live = {}
    /\ issued = {}
    /\ generation = 0
    /\ used = 0
    /\ peak = 0
    /\ staleReleased = FALSE
    /\ alive = TRUE
    /\ last = "init"

Acquire ==
    /\ alive
    /\ generation < MaxGeneration
    /\ \E order \in Orders:
        \E b \in Candidates(order):
          /\ LET lease == [offset |-> b.offset, order |-> order,
                          generation |-> generation + 1]
             IN /\ free' = (free \ {b}) \cup Remainder(b, order)
                /\ live' = live \cup {lease}
                /\ issued' = issued \cup {lease}
                /\ generation' = generation + 1
                /\ used' = used + Pow2(order)
                /\ peak' = IF used + Pow2(order) > peak
                           THEN used + Pow2(order) ELSE peak
                /\ last' = "acquire"
                /\ UNCHANGED <<staleReleased, alive>>

Release ==
    /\ alive
    /\ \E old \in issued:
        \E current \in live:
          /\ old.offset = current.offset /\ old.order = current.order
          /\ (~CheckGeneration \/ old.generation = current.generation)
          /\ LET plain == Block(current.offset, current.order)
             IN /\ live' = live \ {current}
                /\ free' = Coalesce(free \cup {plain}, plain)
                /\ used' = used - Pow2(current.order)
                /\ staleReleased' = (staleReleased \/ (old.generation # current.generation))
                /\ last' = "release"
                /\ UNCHANGED <<issued, generation, peak, alive>>

Destroy ==
    /\ alive /\ live = {}
    /\ alive' = FALSE
    /\ free' = {}
    /\ last' = "destroy"
    /\ UNCHANGED <<live, issued, generation, used, peak, staleReleased>>

Done == ~alive /\ UNCHANGED vars
Next == Acquire \/ Release \/ Destroy \/ Done
Spec == Init /\ [][Next]_vars

TypeOK ==
    /\ free \subseteq {Block(offset, order): offset \in 0..3, order \in Orders}
    /\ \A b \in free: b.offset + Pow2(b.order) <= Capacity /\ b.offset % Pow2(b.order) = 0
    /\ live \subseteq [offset: 0..3, order: Orders, generation: 1..MaxGeneration]
    /\ issued \subseteq [offset: 0..3, order: Orders, generation: 1..MaxGeneration]
    /\ generation \in 0..MaxGeneration
    /\ used \in 0..Capacity
    /\ peak \in 0..Capacity
    /\ staleReleased \in BOOLEAN
    /\ alive \in BOOLEAN
    /\ last \in {"init", "acquire", "release", "destroy"}

NoStaleRelease == ~staleReleased
NoOverlap ==
    /\ \A a, b \in live: a # b => Atoms(a) \cap Atoms(b) = {}
    /\ \A a, b \in free: a # b => Atoms(a) \cap Atoms(b) = {}
    /\ FreeAtoms \cap LiveAtoms = {}
ExactPartition == alive => FreeAtoms \cup LiveAtoms = ReservedAtoms
AlignedBlocks == \A b \in free \cup live: b.offset % Pow2(b.order) = 0
LiveAccounting == used = Cardinality(LiveAtoms)
PeakCoversLive == peak >= used
UniqueTokens == \A a, b \in issued: a.generation = b.generation => a = b
NoAdjacentBuddies == \A a, b \in free: a # b => ~(a.order = b.order /\ BuddyOf(a) = b)
=============================================================================
