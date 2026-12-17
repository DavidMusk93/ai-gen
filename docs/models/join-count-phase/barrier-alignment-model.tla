--------------------------- MODULE ClearBarrier ---------------------------
EXTENDS Naturals, FiniteSets
CONSTANT EarlyClear
VARIABLES built, counted, probed, matched, table, cleared
vars == <<built, counted, probed, matched, table, cleared>>
Workers == 0..1
Init == /\ built = {} /\ counted = {} /\ probed = {}
        /\ matched = {} /\ table = {} /\ cleared = FALSE
Build(w) == /\ w \in Workers \ built /\ built' = built \cup {w}
            /\ table' = table \cup {w}
            /\ UNCHANGED <<counted, probed, matched, cleared>>
BuildCount(w) == /\ w \in built \ counted
                 /\ counted' = counted \cup {w}
                 /\ table' = IF EarlyClear THEN {} ELSE table
                 /\ cleared' = (cleared \/ EarlyClear)
                 /\ UNCHANGED <<built, probed, matched>>
Probe(w) == /\ counted = Workers /\ w \in Workers \ probed
            /\ probed' = probed \cup {w}
            /\ matched' = IF w \in table THEN matched \cup {w} ELSE matched
            /\ UNCHANGED <<built, counted, table, cleared>>
Clear == /\ probed = Workers /\ ~cleared
         /\ table' = {} /\ cleared' = TRUE
         /\ UNCHANGED <<built, counted, probed, matched>>
Next == (\E w \in Workers : Build(w) \/ BuildCount(w) \/ Probe(w)) \/ Clear
Spec == Init /\ [][Next]_vars
TypeOK == /\ built \subseteq Workers /\ counted \subseteq built
          /\ probed \subseteq Workers /\ matched \subseteq probed
          /\ table \subseteq Workers /\ cleared \in BOOLEAN
ClearAfterProbe == cleared => probed = Workers
ProbeExact == probed = Workers => matched = Workers
=============================================================================
