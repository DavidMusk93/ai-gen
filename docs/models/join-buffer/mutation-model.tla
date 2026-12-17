--------------------------- MODULE BuildBuffer ---------------------------
EXTENDS Naturals, Sequences, FiniteSets
CONSTANT DropTail
VARIABLES cursor, buffers, emitted, phase, active, pos, tail, drainingTail
vars == <<cursor, buffers, emitted, phase, active, pos, tail, drainingTail>>

Width == 2
Buckets == 0..1
Rows == 1..7
Key == <<2, 4, 3, 6, 8, 10, 12>>
Owner(r) == Key[r] % 2
Bucket(r) == (Key[r] \div 2) % 2
Eligible(r) == Owner(r) = 0 /\ r # 6
AsSet(s) == {s[i] : i \in 1..Len(s)}

Init == /\ cursor = 0 /\ buffers = [b \in Buckets |-> <<>>]
        /\ emitted = <<>> /\ phase = "scan" /\ active = 0
        /\ pos = 0 /\ tail = 0 /\ drainingTail = FALSE

Scan == /\ phase = "scan" /\ cursor < Len(Key)
        /\ LET r == cursor + 1 IN
           /\ cursor' = r
           /\ IF Eligible(r)
              THEN /\ buffers' = [buffers EXCEPT ![Bucket(r)] = Append(@, r)]
                   /\ active' = Bucket(r) /\ pos' = 0
                   /\ phase' = IF Len(buffers[Bucket(r)]) + 1 = Width
                               THEN "drain" ELSE "scan"
              ELSE UNCHANGED <<buffers, active, pos, phase>>
        /\ UNCHANGED <<emitted, tail, drainingTail>>

EndScan == /\ phase = "scan" /\ cursor = Len(Key)
           /\ phase' = IF DropTail THEN "done" ELSE "tail"
           /\ tail' = 0
           /\ UNCHANGED <<cursor, buffers, emitted, active, pos, drainingTail>>

StartTail == /\ phase = "tail" /\ tail \in Buckets
             /\ active' = tail /\ pos' = 0 /\ phase' = "drain"
             /\ drainingTail' = TRUE
             /\ UNCHANGED <<cursor, buffers, emitted, tail>>

Insert == /\ phase = "drain" /\ pos < Len(buffers[active])
          /\ emitted' = Append(emitted, buffers[active][pos + 1])
          /\ pos' = pos + 1
          /\ UNCHANGED <<cursor, buffers, phase, active, tail, drainingTail>>

DrainDone == /\ phase = "drain" /\ pos = Len(buffers[active])
             /\ buffers' = [buffers EXCEPT ![active] = <<>>] /\ pos' = 0
             /\ phase' = IF drainingTail THEN "tail" ELSE "scan"
             /\ tail' = IF drainingTail THEN tail + 1 ELSE tail
             /\ UNCHANGED <<cursor, emitted, active, drainingTail>>

Finish == /\ phase = "tail" /\ tail = 2 /\ phase' = "done"
          /\ UNCHANGED <<cursor, buffers, emitted, active, pos, tail, drainingTail>>

Next == Scan \/ EndScan \/ StartTail \/ Insert \/ DrainDone \/ Finish
Spec == Init /\ [][Next]_vars
Pending == UNION {AsSet(IF phase = "drain" /\ b = active
                       THEN SubSeq(buffers[b], pos + 1, Len(buffers[b]))
                       ELSE buffers[b]) : b \in Buckets}
TypeOK == /\ cursor \in 0..Len(Key) /\ active \in Buckets /\ tail \in 0..2
          /\ phase \in {"scan", "drain", "tail", "done"}
          /\ pos \in 0..Width /\ buffers \in [Buckets -> Seq(Rows)]
          /\ emitted \in Seq(Rows)
BufferBound == \A b \in Buckets : Len(buffers[b]) <= Width
Ownership == \A r \in AsSet(emitted) \cup Pending : Eligible(r)
ExactlyOnce == /\ Cardinality(AsSet(emitted)) = Len(emitted)
               /\ AsSet(emitted) \cap Pending = {}
               /\ AsSet(emitted) \cup Pending = {r \in 1..cursor : Eligible(r)}
TailComplete == phase = "done" => AsSet(emitted) = {r \in Rows : Eligible(r)}
=============================================================================
