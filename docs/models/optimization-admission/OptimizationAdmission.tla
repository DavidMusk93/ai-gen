--------------------------- MODULE OptimizationAdmission ---------------------------
EXTENDS Naturals, FiniteSets
CONSTANTS GlobalChoice, SkipMeasure

VARIABLES chosen, measured, action
vars == <<chosen, measured, action>>

Cases == 1..3
SparseCase == 1
DenseCase == 2
NoLeverCase == 3
Closure == 1
DenseDeferred == 2
Optimize == 1
Extend == 2

Applicable(c) ==
  IF c = SparseCase THEN Closure
  ELSE IF c = DenseCase THEN DenseDeferred
  ELSE 0

Init ==
  /\ chosen = [c \in Cases |-> 0]
  /\ measured = [c \in Cases |-> 0]
  /\ action = [c \in Cases |-> 0]

Choose(c) ==
  /\ chosen[c] = 0
  /\ action[c] = 0
  /\ Applicable(c) # 0
  /\ chosen' = [chosen EXCEPT ![c] =
       IF GlobalChoice THEN DenseDeferred ELSE Applicable(c)]
  /\ UNCHANGED <<measured, action>>

Measure(c) ==
  /\ chosen[c] # 0
  /\ measured[c] = 0
  /\ measured' = [measured EXCEPT ![c] = 1]
  /\ UNCHANGED <<chosen, action>>

Decide(c) ==
  /\ action[c] = 0
  /\ (chosen[c] # 0 \/ Applicable(c) = 0)
  /\ (measured[c] = 1 \/ SkipMeasure \/ Applicable(c) = 0)
  /\ action' = [action EXCEPT ![c] =
       IF Applicable(c) # 0 /\ chosen[c] = Applicable(c) /\
          (measured[c] = 1 \/ SkipMeasure)
       THEN Optimize ELSE Extend]
  /\ UNCHANGED <<chosen, measured>>

Next == \E c \in Cases : Choose(c) \/ Measure(c) \/ Decide(c)
Spec == Init /\ [][Next]_vars

TypeOK ==
  /\ \A c \in Cases : chosen[c] \in {0, Closure, DenseDeferred}
  /\ \A c \in Cases : measured[c] \in {0, 1}
  /\ \A c \in Cases : action[c] \in {0, Optimize, Extend}

PerCasePattern ==
  \A c \in Cases :
    action[c] # 0 => chosen[c] = Applicable(c)

NoUnmeasuredPromotion ==
  \A c \in Cases :
    action[c] = Optimize => measured[c] = 1

DecisionOutcome ==
  \A c \in Cases :
    action[c] # 0 =>
      (action[c] = Optimize <=>
         (Applicable(c) # 0 /\ chosen[c] = Applicable(c) /\ measured[c] = 1))

=============================================================================
