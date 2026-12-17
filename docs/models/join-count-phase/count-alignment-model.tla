--------------------------- MODULE CountPhase ---------------------------
EXTENDS Naturals, FiniteSets
CONSTANT IgnoreClear
VARIABLES defer, build, probe, clear, phase, index, seen, table, visits
vars == <<defer, build, probe, clear, phase, index, seen, table, visits>>
Slots == 0..2
InitialTable == {0, 2}
Required == ~defer \/ ~build \/ probe \/ clear
Init == /\ defer \in BOOLEAN /\ build \in BOOLEAN
        /\ probe \in BOOLEAN /\ clear \in BOOLEAN
        /\ phase = "gate" /\ index = 0 /\ seen = 0
        /\ table = InitialTable /\ visits = 0
Gate == /\ phase = "gate"
        /\ phase' = IF ~defer \/ ~build \/ probe \/ (clear /\ ~IgnoreClear)
                     THEN "scan" ELSE "done"
        /\ UNCHANGED <<defer, build, probe, clear, index, seen, table, visits>>
Scan == /\ phase = "scan" /\ index \in Slots
        /\ seen' = seen + IF index \in table THEN 1 ELSE 0
        /\ table' = IF clear THEN table \ {index} ELSE table
        /\ visits' = visits + 1 /\ index' = index + 1
        /\ UNCHANGED <<defer, build, probe, clear, phase>>
Finish == /\ phase = "scan" /\ index = 3 /\ phase' = "done"
          /\ UNCHANGED <<defer, build, probe, clear, index, seen, table, visits>>
Next == Gate \/ Scan \/ Finish
Spec == Init /\ [][Next]_vars
TypeOK == /\ phase \in {"gate", "scan", "done"}
          /\ index \in 0..3 /\ visits \in 0..3 /\ seen \in 0..2
          /\ table \subseteq Slots
CountMatches == phase = "done" /\ Required => seen = Cardinality(InitialTable)
NoDeferredReads == ~Required => visits = 0 /\ seen = 0 /\ table = InitialTable
ClearHonored == phase = "done" /\ clear => table = {}
TablePreserved == ~clear => table = InitialTable
=============================================================================
