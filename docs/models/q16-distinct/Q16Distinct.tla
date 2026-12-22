--------------------------- MODULE Q16Distinct ---------------------------
EXTENDS Naturals, Sequences, FiniteSets
CONSTANTS CountPairsNotDistinct, IncludeBadSupplier, DropPartFilter

VARIABLES stage, probeKeys, counts
vars == <<stage, probeKeys, counts>>

Parts == 1..4
Suppliers == 1..2
Groups == 1..2
GroupSuppliers == Groups \X Suppliers
RawPairs == << <<1, 1>>, <<1, 2>>, <<2, 1>>, <<3, 2>>, <<4, 1>> >>

PartGroup(p) == IF p = 1 \/ p = 2 THEN 1 ELSE 2
PartValid(p) == p # 4
SupplierValid(s) == s # 2

PairExists(p, s) ==
  \E i \in 1..Len(RawPairs) : RawPairs[i][1] = p /\ RawPairs[i][2] = s

RowSelected(p, s) ==
  /\ (PartValid(p) \/ DropPartFilter)
  /\ (SupplierValid(s) \/ IncludeBadSupplier)

SelectedPartSuppliers ==
  {pair \in Parts \X Suppliers : PairExists(pair[1], pair[2]) /\ RowSelected(pair[1], pair[2])}

ExportedKeys ==
  {pair \in GroupSuppliers :
     \E p \in Parts : PartGroup(p) = pair[1] /\ <<p, pair[2]>> \in SelectedPartSuppliers}

GoodKeys ==
  {pair \in GroupSuppliers : SupplierValid(pair[2])}

ExpectedCount(g) ==
  Cardinality({pair \in GroupSuppliers :
     pair[1] = g /\ SupplierValid(pair[2]) /\
     \E p \in Parts : PartValid(p) /\ PartGroup(p) = g /\ PairExists(p, pair[2])})

ActualCount(g) ==
  IF CountPairsNotDistinct THEN
    Cardinality({i \in 1..Len(RawPairs) :
       RowSelected(RawPairs[i][1], RawPairs[i][2]) /\
       PartGroup(RawPairs[i][1]) = g})
  ELSE
    Cardinality({pair \in ExportedKeys : pair[1] = g})

Init ==
  /\ stage = 0
  /\ probeKeys = {}
  /\ counts = [g \in Groups |-> 0]

Export ==
  /\ stage = 0
  /\ stage' = 1
  /\ probeKeys' = ExportedKeys
  /\ UNCHANGED counts

Count ==
  /\ stage = 1
  /\ stage' = 2
  /\ counts' = [g \in Groups |-> ActualCount(g)]
  /\ UNCHANGED probeKeys

Next == Export \/ Count
Spec == Init /\ [][Next]_vars

TypeOK ==
  /\ stage \in {0, 1, 2}
  /\ \A g \in Groups : counts[g] \in 0..Len(RawPairs)
  /\ probeKeys \subseteq GroupSuppliers

DistinctExact ==
  stage = 2 => \A g \in Groups : counts[g] = ExpectedCount(g)

QualifyingGroups ==
  stage = 2 => \A g \in Groups :
    (counts[g] > 0) <=> (ExpectedCount(g) > 0)

ExportedKeysValid ==
  stage >= 1 => ExportedKeys \subseteq GoodKeys

=============================================================================
