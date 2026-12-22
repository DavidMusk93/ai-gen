------------------------- MODULE Q2ArgminClosure --------------------------
EXTENDS Naturals, Sequences, FiniteSets
CONSTANTS DropTypeFilter, DropSizeFilter, IncludeNonEurope, PickMax, KeepFirstTie, SortWrong

VARIABLES stage, selected, output
vars == <<stage, selected, output>>

Suppliers == 1..4
Europe == {1, 2, 3}
Parts == 1..3
PartSize15 == {1, 2}
PartBrass == {1, 3}
RawPairs == <<
  [part |-> 1, supplier |-> 1, cost |-> 10],
  [part |-> 1, supplier |-> 2, cost |-> 10],
  [part |-> 1, supplier |-> 3, cost |-> 20],
  [part |-> 1, supplier |-> 4, cost |-> 1],
  [part |-> 2, supplier |-> 3, cost |-> 5],
  [part |-> 2, supplier |-> 4, cost |-> 1],
  [part |-> 3, supplier |-> 1, cost |-> 4]
>>
RightOrder == <<4, 6, 1, 7, 2, 3, 5>>
WrongOrder == <<4, 6, 2, 1, 7, 3, 5>>
AllRowIds == 1..Len(RawPairs)
CostSet == 0..100

RECURSIVE Keep(_, _)
Keep(seq, S) ==
  IF seq = <<>> THEN <<>>
  ELSE IF Head(seq) \in S THEN <<Head(seq)>> \o Keep(Tail(seq), S)
  ELSE Keep(Tail(seq), S)

FilteredParts ==
  {p \in Parts :
    (p \in PartSize15 \/ DropSizeFilter) /\ (p \in PartBrass \/ DropTypeFilter)}
EligibleSuppliers == {s \in Suppliers : s \in Europe \/ IncludeNonEurope}
EligiblePairs ==
  {i \in 1..Len(RawPairs) :
    RawPairs[i].part \in FilteredParts /\
    RawPairs[i].supplier \in EligibleSuppliers}

MinOf(S) == CHOOSE x \in S : \A y \in S : x <= y
MaxOf(S) == CHOOSE x \in S : \A y \in S : x >= y
CostsForPart(p) ==
  {c \in CostSet :
    \E i \in EligiblePairs : RawPairs[i].part = p /\ RawPairs[i].cost = c}
ChosenCost(p) ==
  IF CostsForPart(p) = {} THEN 0
  ELSE IF PickMax THEN MaxOf(CostsForPart(p))
  ELSE MinOf(CostsForPart(p))
MinSupplier(p) ==
  CHOOSE s \in Suppliers :
    /\ (\E i \in EligiblePairs : RawPairs[i].part = p /\ RawPairs[i].supplier = s)
    /\ (\A j \in EligiblePairs : RawPairs[j].part = p => s <= RawPairs[j].supplier)

SelectedIndices ==
  {i \in EligiblePairs :
    /\ RawPairs[i].cost = ChosenCost(RawPairs[i].part)
    /\ (~KeepFirstTie \/
        RawPairs[i].supplier = MinSupplier(RawPairs[i].part))}
SelectedRows == SelectedIndices

StandardPairs ==
  {i \in 1..Len(RawPairs) :
    RawPairs[i].part \in {1} /\ RawPairs[i].supplier \in Europe}
StandardCosts(p) ==
  {c \in CostSet :
    \E i \in StandardPairs : RawPairs[i].part = p /\ RawPairs[i].cost = c}
StandardMin(p) == MinOf(StandardCosts(p))
StandardIndices ==
  {i \in StandardPairs : RawPairs[i].cost = StandardMin(RawPairs[i].part)}
ExpectedRows == StandardIndices

OrderSeq == IF SortWrong THEN WrongOrder ELSE RightOrder

Init ==
  /\ stage = 0
  /\ selected = {}
  /\ output = <<>>

Export ==
  /\ stage = 0
  /\ stage' = 1
  /\ selected' = SelectedRows
  /\ UNCHANGED output

Format ==
  /\ stage = 1
  /\ stage' = 2
  /\ output' = Keep(OrderSeq, selected)
  /\ UNCHANGED selected

Next == Export \/ Format
Spec == Init /\ [][Next]_vars

TypeOK ==
  /\ stage \in {0, 1, 2}
  /\ selected \subseteq AllRowIds
  /\ output \in Seq(AllRowIds)

OutputExact ==
  stage = 2 => output = Keep(RightOrder, ExpectedRows)

TwoWinners ==
  Cardinality(ExpectedRows) = 2

=============================================================================
