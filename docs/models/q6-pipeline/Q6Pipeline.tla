--------------------------- MODULE Q6Pipeline ---------------------------
EXTENDS Naturals, Sequences, FiniteSets
CONSTANT DropTail
VARIABLES base, queue, drain, stage, stagedOut, fbase, pos, fusedOut, done
vars == <<base, queue, drain, stage, stagedOut, fbase, pos, fusedOut, done>>
N == 7
Width == 2
Rows == 1..N
Dates == <<8766, 8766, 9131, 9130, 8765, 8766, 9129>>
Quantity == <<23, 24, 23, 23, 22, 21, 23>>
Discount == <<5, 5, 7, 7, 6, 4, 6>>
Price == <<1, 2, 3, 4, 5, 6, 7>>
Eligible(r) == Dates[r] >= 8766 /\ Dates[r] < 9131
               /\ Quantity[r] < 24 /\ Discount[r] >= 5 /\ Discount[r] <= 7
RECURSIVE Selected(_), Revenue(_)
Selected(n) == IF n = 0 THEN <<>> ELSE IF Eligible(n)
               THEN Append(Selected(n - 1), n) ELSE Selected(n - 1)
Revenue(rows) == IF Len(rows) = 0 THEN 0 ELSE
                Price[Head(rows)] * Discount[Head(rows)] + Revenue(Tail(rows))
Limit(b) == IF b + Width < N THEN b + Width ELSE N
Init == /\ base = 0 /\ queue = <<>> /\ drain = 0
        /\ stage = "decode" /\ stagedOut = <<>>
        /\ fbase = 0 /\ pos = 0 /\ fusedOut = <<>> /\ done = FALSE
Decode == /\ stage = "decode" /\ base + Len(queue) < Limit(base)
          /\ queue' = Append(queue, base + Len(queue) + 1)
          /\ UNCHANGED <<base, drain, stage, stagedOut, fbase, pos, fusedOut, done>>
DecodeDone == /\ stage = "decode" /\ base + Len(queue) = Limit(base)
              /\ stage' = IF base = N THEN "done" ELSE "aggregate"
              /\ UNCHANGED <<base, queue, drain, stagedOut, fbase, pos, fusedOut, done>>
Aggregate == /\ stage = "aggregate" /\ drain < Len(queue)
             /\ LET r == queue[drain + 1] IN
                stagedOut' = IF Eligible(r) THEN Append(stagedOut, r) ELSE stagedOut
             /\ drain' = drain + 1
             /\ UNCHANGED <<base, queue, stage, fbase, pos, fusedOut, done>>
BatchDone == /\ stage = "aggregate" /\ drain = Len(queue)
             /\ base' = base + Len(queue) /\ queue' = <<>> /\ drain' = 0
             /\ stage' = "decode"
             /\ UNCHANGED <<stagedOut, fbase, pos, fusedOut, done>>
FusedRow == /\ ~done /\ fbase + pos < Limit(fbase)
            /\ ~(DropTail /\ fbase + Width > N)
            /\ LET r == fbase + pos + 1 IN
               fusedOut' = IF Eligible(r) THEN Append(fusedOut, r) ELSE fusedOut
            /\ pos' = pos + 1
            /\ UNCHANGED <<base, queue, drain, stage, stagedOut, fbase, done>>
FusedBatch == /\ ~done
              /\ (fbase + pos = Limit(fbase) \/ (DropTail /\ fbase + Width > N))
              /\ fbase' = Limit(fbase) /\ pos' = 0
              /\ done' = (Limit(fbase) = N)
              /\ UNCHANGED <<base, queue, drain, stage, stagedOut, fusedOut>>
Next == Decode \/ DecodeDone \/ Aggregate \/ BatchDone \/ FusedRow \/ FusedBatch
Spec == Init /\ [][Next]_vars
TypeOK == /\ base \in 0..N /\ fbase \in 0..N /\ pos \in 0..Width
          /\ queue \in Seq(Rows) /\ drain \in 0..Len(queue)
          /\ stagedOut \in Seq(Rows) /\ fusedOut \in Seq(Rows)
          /\ stage \in {"decode", "aggregate", "done"} /\ done \in BOOLEAN
BufferBound == Len(queue) <= Width
StagedPrefix == stagedOut = Selected(base + drain)
FusedPrefix == ~done => fusedOut = Selected(fbase + pos)
StagedComplete == stage = "done" => stagedOut = Selected(N)
FusedComplete == done => fusedOut = Selected(N)
SameRevenue == stage = "done" /\ done => Revenue(stagedOut) = Revenue(fusedOut)
=============================================================================
