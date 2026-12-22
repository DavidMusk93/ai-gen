--------------------------- MODULE Q21LateClosure ---------------------------
EXTENDS Naturals, Sequences, FiniteSets
CONSTANTS DropLateUniqueness, DropOtherSupplier, DropNationFilter, DropOrderStatus

VARIABLES stage, exported, counts
vars == <<stage, exported, counts>>

Suppliers == 1..3
SaudiSuppliers == {1, 3}
OrderStatus == <<"F", "F", "O", "F", "F">>
RawRows == <<
  [order |-> 1, supplier |-> 1, late |-> TRUE],
  [order |-> 1, supplier |-> 2, late |-> FALSE],
  [order |-> 1, supplier |-> 1, late |-> TRUE],
  [order |-> 2, supplier |-> 1, late |-> TRUE],
  [order |-> 2, supplier |-> 2, late |-> TRUE],
  [order |-> 3, supplier |-> 1, late |-> TRUE],
  [order |-> 3, supplier |-> 2, late |-> FALSE],
  [order |-> 4, supplier |-> 1, late |-> TRUE],
  [order |-> 5, supplier |-> 2, late |-> TRUE],
  [order |-> 5, supplier |-> 3, late |-> FALSE]
>>

OtherSupplierExists(i) ==
  \E j \in 1..Len(RawRows) :
    /\ RawRows[j].order = RawRows[i].order
    /\ RawRows[j].supplier # RawRows[i].supplier

OtherLateSupplierExists(i) ==
  \E j \in 1..Len(RawRows) :
    /\ RawRows[j].order = RawRows[i].order
    /\ RawRows[j].supplier # RawRows[i].supplier
    /\ RawRows[j].late

StandardQualifies(i) ==
  /\ OrderStatus[RawRows[i].order] = "F"
  /\ RawRows[i].late
  /\ OtherSupplierExists(i)
  /\ ~OtherLateSupplierExists(i)
  /\ RawRows[i].supplier \in SaudiSuppliers

ExportQualifies(i) ==
  /\ (OrderStatus[RawRows[i].order] = "F" \/ DropOrderStatus)
  /\ RawRows[i].late
  /\ (OtherSupplierExists(i) \/ DropOtherSupplier)
  /\ (~OtherLateSupplierExists(i) \/ DropLateUniqueness)
  /\ (RawRows[i].supplier \in SaudiSuppliers \/ DropNationFilter)

ExportedIndices == {i \in 1..Len(RawRows) : ExportQualifies(i)}

ExpectedCount(s) ==
  Cardinality({i \in 1..Len(RawRows) :
    RawRows[i].supplier = s /\ StandardQualifies(i)})

Counted(s) ==
  IF s \in SaudiSuppliers
  THEN Cardinality({i \in exported : RawRows[i].supplier = s})
  ELSE 0

Init ==
  /\ stage = 0
  /\ exported = {}
  /\ counts = [s \in Suppliers |-> 0]

Export ==
  /\ stage = 0
  /\ stage' = 1
  /\ exported' = ExportedIndices
  /\ UNCHANGED counts

Count ==
  /\ stage = 1
  /\ stage' = 2
  /\ counts' = [s \in Suppliers |-> Counted(s)]
  /\ UNCHANGED exported

Next == Export \/ Count
Spec == Init /\ [][Next]_vars

TypeOK ==
  /\ stage \in {0, 1, 2}
  /\ exported \subseteq 1..Len(RawRows)
  /\ \A s \in Suppliers : counts[s] \in 0..Len(RawRows)

LateClosureExact ==
  stage = 2 => \A s \in Suppliers : counts[s] = ExpectedCount(s)

SaudiOnlyProbe ==
  stage >= 1 => \A i \in exported : RawRows[i].supplier \in SaudiSuppliers

DuplicateLateRowsCounted ==
  stage = 2 => counts[1] = 2

=============================================================================
