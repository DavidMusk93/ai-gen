--------------------------- MODULE CountBound ---------------------------
EXTENDS Naturals
CONSTANTS MaxCount, PermitOversize
VARIABLES rows, visited, stored, phase
vars == <<rows, visited, stored, phase>>

Init == /\ rows \in 0..(MaxCount + 1)
        /\ visited = 0 /\ stored = 0 /\ phase = "validate"

Validate == /\ phase = "validate"
            /\ phase' = IF rows <= MaxCount \/ PermitOversize
                         THEN "probe" ELSE "rejected"
            /\ UNCHANGED <<rows, visited, stored>>

Probe == /\ phase = "probe" /\ visited < rows
         /\ visited' = visited + 1
         /\ stored' = (stored + 1) % (MaxCount + 1)
         /\ UNCHANGED <<rows, phase>>

Finish == /\ phase = "probe" /\ visited = rows
          /\ phase' = "done" /\ UNCHANGED <<rows, visited, stored>>

Next == Validate \/ Probe \/ Finish
Spec == Init /\ [][Next]_vars
CountExact == phase \in {"probe", "done"} => stored = visited
TypeOK == /\ visited \in 0..rows /\ stored \in 0..MaxCount
          /\ phase \in {"validate", "probe", "done", "rejected"}
=============================================================================
