------------------------ MODULE Q20ThresholdClosure ------------------------
EXTENDS Naturals, Sequences, FiniteSets
CONSTANTS DropForestFilter, ThresholdGE, Include1995, DropCanadaFilter

VARIABLES stage, probeKeys, counts
vars == <<stage, probeKeys, counts>>

Suppliers == 1..5
Canada == {1, 2, 3, 4}
ForestParts == {1, 2}
RankOrder == <<3, 1, 2, 4, 5>>
RawPairs == <<
  [part |-> 1, supplier |-> 1, avail |-> 100, qty94 |-> 19900, qty95 |-> 0],
  [part |-> 2, supplier |-> 2, avail |-> 50, qty94 |-> 10000, qty95 |-> 0],
  [part |-> 1, supplier |-> 3, avail |-> 100, qty94 |-> 10000, qty95 |-> 30000],
  [part |-> 3, supplier |-> 4, avail |-> 5000, qty94 |-> 100, qty95 |-> 0],
  [part |-> 1, supplier |-> 5, avail |-> 100, qty94 |-> 19900, qty95 |-> 0]
>>

RECURSIVE Keep(_, _)
Keep(seq, S) ==
  IF seq = <<>> THEN <<>>
  ELSE IF Head(seq) \in S THEN <<Head(seq)>> \o Keep(Tail(seq), S)
  ELSE Keep(Tail(seq), S)

StandardPairQualifies(i) ==
  /\ RawPairs[i].part \in ForestParts
  /\ RawPairs[i].avail * 200 > RawPairs[i].qty94

QtyForMutation(i) ==
  RawPairs[i].qty94 + (IF Include1995 THEN RawPairs[i].qty95 ELSE 0)

MutationPairQualifies(i) ==
  /\ (RawPairs[i].part \in ForestParts \/ DropForestFilter)
  /\ (IF ThresholdGE
      THEN RawPairs[i].avail * 200 >= QtyForMutation(i)
      ELSE RawPairs[i].avail * 200 > QtyForMutation(i))

ExpectedSet ==
  {s \in Canada :
    \E i \in 1..Len(RawPairs) :
      RawPairs[i].supplier = s /\ StandardPairQualifies(i)}

ExportedSuppliers ==
  {RawPairs[i].supplier : i \in {j \in 1..Len(RawPairs) :
    MutationPairQualifies(j)}}

ProbeSet ==
  {s \in ExportedSuppliers : s \in Canada \/ DropCanadaFilter}

Counted(s) ==
  IF s \in Canada
  THEN Cardinality({p \in probeKeys : p = s})
  ELSE 0

ExpectedOutput == Keep(RankOrder, ExpectedSet)
ActualOutput == Keep(RankOrder, {s \in Suppliers : counts[s] > 0})

Init ==
  /\ stage = 0
  /\ probeKeys = {}
  /\ counts = [s \in Suppliers |-> 0]

Export ==
  /\ stage = 0
  /\ stage' = 1
  /\ probeKeys' = ProbeSet
  /\ UNCHANGED counts

Count ==
  /\ stage = 1
  /\ stage' = 2
  /\ counts' = [s \in Suppliers |-> Counted(s)]
  /\ UNCHANGED probeKeys

Next == Export \/ Count
Spec == Init /\ [][Next]_vars

TypeOK ==
  /\ stage \in {0, 1, 2}
  /\ probeKeys \subseteq Suppliers
  /\ \A s \in Suppliers : counts[s] \in 0..Len(RawPairs)

OutputExact ==
  stage = 2 => ActualOutput = ExpectedOutput

ProbeKeysAreCanada ==
  stage >= 1 => probeKeys \subseteq Canada

TwoQualifyingSuppliers ==
  Cardinality(ExpectedSet) = 2

=============================================================================
