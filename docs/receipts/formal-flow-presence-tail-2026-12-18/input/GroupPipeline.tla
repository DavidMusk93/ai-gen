--------------------------- MODULE GroupPipeline ---------------------------
EXTENDS Naturals, Sequences
CONSTANTS DropTail, AliasStride, DropMask, MisplaceLane,
          DropVectorTail, DropVectorMask, MisplaceVectorLane,
          SkipPresentGroup
VARIABLES directPos, maskedPos, packedPos, vectorPos, direct, masked, packed, vs
vars == <<directPos, maskedPos, packedPos, vectorPos, direct, masked, packed, vs>>
N == 7
Batch == 4
Groups == 0..5
Lanes == 0..7
VWidth == 2
VLanes == 0..(VWidth - 1)
Returnflag == <<0, 0, 1, 1, 2, 2, 2>>
Status == <<0, 1, 0, 1, 0, 1, 1>>
Price == <<1, 2, 3, 4, 5, 6, 7>>
Eligible(r) == r # 6
Group(r) == Returnflag[r] * 2 + Status[r]
DirectGroup(r) == Returnflag[r] * (IF AliasStride THEN 1 ELSE 2) + Status[r]
Zero == [g \in Groups |-> <<0, 0>>]
ZeroLanes == [l \in Lanes |-> 0]
ZeroPacked == [g \in Groups |-> ZeroLanes]
ZeroVec == [g \in Groups |-> [l \in VLanes |-> <<0, 0>>]]
ZeroVs == [lanes |-> ZeroVec, tail |-> Zero]
AddPair(p, r) == <<p[1] + Price[r], p[2] + 1>>
PairPlus(a, b) == <<a[1] + b[1], a[2] + b[2]>>
Add(out, r, g) == IF Eligible(r) THEN
                 [out EXCEPT ![g] = AddPair(out[g], r)] ELSE out
AddPacked(out, r, g) ==
  LET old == out[g]
      update == IF Eligible(r) \/ DropMask THEN
                  IF MisplaceLane THEN
                    [old EXCEPT ![0] = old[1] + 1, ![1] = old[0] + Price[r]]
                  ELSE
                    [old EXCEPT ![0] = old[0] + Price[r], ![1] = old[1] + 1]
                ELSE old
  IN [out EXCEPT ![g] = update]
RECURSIVE Expected(_), DirectRange(_, _, _)
Expected(n) == IF n = 0 THEN Zero ELSE Add(Expected(n - 1), n, Group(n))
DirectRange(out, lo, hi) == IF lo > hi THEN out ELSE
                          DirectRange(Add(out, lo, DirectGroup(lo)), lo + 1, hi)
RECURSIVE MaskedRange(_, _, _), PackedRange(_, _, _)
MaskedRange(out, lo, hi) == IF lo > hi THEN out ELSE
  LET next == [g \in Groups |-> IF Eligible(lo) /\ Group(lo) = g
              THEN AddPair(out[g], lo) ELSE out[g]]
  IN MaskedRange(next, lo + 1, hi)
PackedRange(out, lo, hi) == IF lo > hi THEN out ELSE
  PackedRange(AddPacked(out, lo, Group(lo)), lo + 1, hi)
ProjectPacked(p) == [g \in Groups |-> <<p[g][0], p[g][1]>>]
Limit(p) == IF p + Batch < N THEN p + Batch ELSE N
BatchStartFor(r) == ((r - 1) \div Batch) * Batch
BatchEndFor(r) == IF BatchStartFor(r) + Batch < N
                  THEN BatchStartFor(r) + Batch ELSE N
LaneIdx(r, pos) == IF MisplaceVectorLane
                   THEN (VWidth - 1) - ((r - pos - 1) % VWidth)
                   ELSE ((r - pos - 1) % VWidth)
VecStep(st, r, pos, hi) ==
  LET g == Group(r)
      full == ((hi - pos) \div VWidth) * VWidth
      lane == LaneIdx(r, pos)
  IN IF r - pos <= full THEN
       IF (Eligible(r) \/ DropVectorMask) /\
          (SkipPresentGroup = FALSE \/ g # 0) THEN
         [st EXCEPT !.lanes = [st.lanes EXCEPT ![g][lane] =
            AddPair(st.lanes[g][lane], r)]]
       ELSE st
     ELSE IF Eligible(r) /\ (DropVectorTail = FALSE) /\
             (SkipPresentGroup = FALSE \/ g # 0) THEN
       [st EXCEPT !.tail = [st.tail EXCEPT ![g] = AddPair(st.tail[g], r)]]
     ELSE st
VecStepGood(st, r, pos, hi) ==
  LET g == Group(r)
      full == ((hi - pos) \div VWidth) * VWidth
      lane == ((r - pos - 1) % VWidth)
  IN IF r - pos <= full THEN
       IF Eligible(r) THEN
         [st EXCEPT !.lanes = [st.lanes EXCEPT ![g][lane] =
            AddPair(st.lanes[g][lane], r)]]
       ELSE st
     ELSE IF Eligible(r) THEN
       [st EXCEPT !.tail = [st.tail EXCEPT ![g] = AddPair(st.tail[g], r)]]
     ELSE st
RECURSIVE VecRange(_, _, _, _), ExpectedVs(_)
VecRange(st, pos, lo, hi) == IF lo > hi THEN st ELSE
  VecRange(VecStep(st, lo, pos, hi), pos, lo + 1, hi)
ExpectedVs(n) == IF n = 0 THEN ZeroVs ELSE
  VecStepGood(ExpectedVs(n - 1), n, BatchStartFor(n), BatchEndFor(n))
ReduceVs(st) == [g \in Groups |->
  PairPlus(PairPlus(st.lanes[g][0], st.lanes[g][1]), st.tail[g])]
Init == /\ directPos = 0 /\ maskedPos = 0 /\ packedPos = 0 /\ vectorPos = 0
        /\ direct = Zero /\ masked = Zero /\ packed = ZeroPacked /\ vs = ZeroVs
DirectBatch == /\ directPos < N
  /\ LET hi == IF DropTail /\ Limit(directPos) = N THEN N - 1 ELSE Limit(directPos)
     IN direct' = DirectRange(direct, directPos + 1, hi)
  /\ directPos' = Limit(directPos)
  /\ UNCHANGED <<maskedPos, packedPos, vectorPos, masked, packed, vs>>
MaskedBatch == /\ maskedPos < N
  /\ masked' = MaskedRange(masked, maskedPos + 1, Limit(maskedPos))
  /\ maskedPos' = Limit(maskedPos)
  /\ UNCHANGED <<directPos, packedPos, vectorPos, direct, packed, vs>>
PackedBatch == /\ packedPos < N
  /\ LET hi == IF DropTail /\ Limit(packedPos) = N THEN N - 1 ELSE Limit(packedPos)
     IN packed' = PackedRange(packed, packedPos + 1, hi)
  /\ packedPos' = Limit(packedPos)
  /\ UNCHANGED <<directPos, maskedPos, vectorPos, direct, masked, vs>>
VectorBatch == /\ vectorPos < N
  /\ LET hi == Limit(vectorPos)
     IN vs' = VecRange(vs, vectorPos, vectorPos + 1, hi)
  /\ vectorPos' = Limit(vectorPos)
  /\ UNCHANGED <<directPos, maskedPos, packedPos, direct, masked, packed>>
Next == DirectBatch \/ MaskedBatch \/ PackedBatch \/ VectorBatch
Spec == Init /\ [][Next]_vars
TypeOK == /\ directPos \in 0..N /\ maskedPos \in 0..N
          /\ packedPos \in 0..N /\ vectorPos \in 0..N
          /\ direct \in [Groups -> (Nat \X Nat)]
          /\ masked \in [Groups -> (Nat \X Nat)]
          /\ packed \in [Groups -> [Lanes -> Nat]]
          /\ vs \in [lanes: [Groups -> [VLanes -> (Nat \X Nat)]],
                     tail: [Groups -> (Nat \X Nat)]]
DirectPrefix == directPos < N => direct = Expected(directPos)
MaskedPrefix == masked = Expected(maskedPos)
DirectComplete == directPos = N => direct = Expected(N)
SameGroups == directPos = N /\ maskedPos = N => direct = masked
PackedPrefix == packedPos < N => ProjectPacked(packed) = Expected(packedPos)
PackedComplete == packedPos = N => ProjectPacked(packed) = Expected(N)
SamePacked == directPos = N /\ packedPos = N => ProjectPacked(packed) = direct
VectorPrefix == vs = ExpectedVs(vectorPos)
VectorComplete == vectorPos = N => ReduceVs(vs) = Expected(N)
SameVector == directPos = N /\ vectorPos = N => ReduceVs(vs) = direct
=============================================================================
