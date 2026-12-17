--------------------------- MODULE GroupPipeline ---------------------------
EXTENDS Naturals, Sequences
CONSTANTS DropTail, AliasStride, DropMask, MisplaceLane
VARIABLES directPos, maskedPos, packedPos, direct, masked, packed
vars == <<directPos, maskedPos, packedPos, direct, masked, packed>>
N == 7
Batch == 2
Groups == 0..5
Lanes == 0..7
Returnflag == <<0, 0, 1, 1, 2, 2, 2>>
Status == <<0, 1, 0, 1, 0, 1, 1>>
Price == <<1, 2, 3, 4, 5, 6, 7>>
Eligible(r) == r # 6
Group(r) == Returnflag[r] * 2 + Status[r]
DirectGroup(r) == Returnflag[r] * (IF AliasStride THEN 1 ELSE 2) + Status[r]
Zero == [g \in Groups |-> <<0, 0>>]
ZeroLanes == [l \in Lanes |-> 0]
ZeroPacked == [g \in Groups |-> ZeroLanes]
Add(out, r, g) == IF Eligible(r) THEN
                 [out EXCEPT ![g] = <<@[1] + Price[r], @[2] + 1>>] ELSE out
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
              THEN <<out[g][1] + Price[lo], out[g][2] + 1>> ELSE out[g]]
  IN MaskedRange(next, lo + 1, hi)
PackedRange(out, lo, hi) == IF lo > hi THEN out ELSE
  PackedRange(AddPacked(out, lo, Group(lo)), lo + 1, hi)
ProjectPacked(p) == [g \in Groups |-> <<p[g][0], p[g][1]>>]
Limit(p) == IF p + Batch < N THEN p + Batch ELSE N
Init == /\ directPos = 0 /\ maskedPos = 0 /\ packedPos = 0
        /\ direct = Zero /\ masked = Zero /\ packed = ZeroPacked
DirectBatch == /\ directPos < N
  /\ LET hi == IF DropTail /\ Limit(directPos) = N THEN N - 1 ELSE Limit(directPos)
     IN direct' = DirectRange(direct, directPos + 1, hi)
  /\ directPos' = Limit(directPos)
  /\ UNCHANGED <<maskedPos, packedPos, masked, packed>>
MaskedBatch == /\ maskedPos < N
  /\ masked' = MaskedRange(masked, maskedPos + 1, Limit(maskedPos))
  /\ maskedPos' = Limit(maskedPos)
  /\ UNCHANGED <<directPos, packedPos, direct, packed>>
PackedBatch == /\ packedPos < N
  /\ LET hi == IF DropTail /\ Limit(packedPos) = N THEN N - 1 ELSE Limit(packedPos)
     IN packed' = PackedRange(packed, packedPos + 1, hi)
  /\ packedPos' = Limit(packedPos)
  /\ UNCHANGED <<directPos, maskedPos, direct, masked>>
Next == DirectBatch \/ MaskedBatch \/ PackedBatch
Spec == Init /\ [][Next]_vars
TypeOK == /\ directPos \in 0..N /\ maskedPos \in 0..N /\ packedPos \in 0..N
          /\ direct \in [Groups -> (Nat \X Nat)]
          /\ masked \in [Groups -> (Nat \X Nat)]
          /\ packed \in [Groups -> [Lanes -> Nat]]
DirectPrefix == directPos < N => direct = Expected(directPos)
MaskedPrefix == masked = Expected(maskedPos)
DirectComplete == directPos = N => direct = Expected(N)
SameGroups == directPos = N /\ maskedPos = N => direct = masked
PackedPrefix == packedPos < N => ProjectPacked(packed) = Expected(packedPos)
PackedComplete == packedPos = N => ProjectPacked(packed) = Expected(N)
SamePacked == directPos = N /\ packedPos = N => ProjectPacked(packed) = direct
=============================================================================
