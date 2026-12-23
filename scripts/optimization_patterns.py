"""Declarative per-case optimization patterns evaluated by auto-plan.

A pattern is a falsifiable rule over normalized receipt facts, never a query
name lookup and never a global winner. Matches are hypotheses for a paired grid;
they do not enter the measured above-margin candidate list by themselves.
"""

PATTERNS = (
    {
        "id": "row_local_predicate_closure",
        "family": "predicate_closure",
        "kind": "candidate",
        "title": "Collapse multi-predicate row closure into one exported flag",
        "conditions": (
            ("sorted_merge", "==", 1),
            ("probe_predicates", ">=", 2),
        ),
        "lever": (
            "export the row-local probe predicate closure as one i32 flag, "
            "then re-admit mask/skip paths under a paired grid"
        ),
        "expected_effect": (
            "removes repeated per-row predicate work and can enable block16 "
            "match-mask admission"
        ),
        "evidence": (
            {"round": "0118", "query": "q12", "delta": "-52.3%/-49.0%"},
            {"round": "0129", "query": "q19", "delta": "-65.1%/-64.0%"},
            {"round": "0137", "query": "q7", "delta": "-5.6%/-6.3%"},
            {"round": "0137", "query": "q14", "delta": "-1.5%/-1.6%"},
            {"round": "0137", "query": "q15", "delta": "-7.8%/-8.9%"},
        ),
        "doc": "feedback/0127-q12-predicate-flag.md",
    },
    {
        "id": "sparse_sorted_merge_admission",
        "family": "admission_regime",
        "kind": "regime",
        "title": "Low-selectivity sorted merge uses sparse skip admission",
        "conditions": (
            ("sorted_merge", "==", 1),
            ("build_passing_ratio", "<=", 0.05),
            ("join_ratio", "<=", 0.01),
        ),
        "lever": (
            "keep sparse skip-block or match-mask admission; do not force "
            "dense run masks on this case"
        ),
        "expected_effect": (
            "avoids touching build groups and probe matches outside the "
            "measured key range"
        ),
        "evidence": (
            {"round": "0125", "query": "q5", "delta": "0.063363/0.076758"},
            {"round": "0128", "query": "q17", "delta": "0.036807/0.053189"},
            {"round": "0129", "query": "q19", "delta": "0.022580/0.016699"},
        ),
        "doc": "feedback/0113-join-selectivity-strategy.md",
    },
    {
        "id": "dense_deferred_group_accum",
        "family": "admission_regime",
        "kind": "regime",
        "title": "High-match dense sorted merge defers group accumulation",
        "conditions": (
            ("sorted_merge", "==", 1),
            ("join_ratio", ">=", 0.25),
            ("groups_per_probe", ">=", 0.05),
        ),
        "lever": (
            "keep dense deferred group accumulation and mask compaction; "
            "do not pay sparse skip loops per row"
        ),
        "expected_effect": (
            "keeps group sums/counts in registers and writes each group once"
        ),
        "evidence": (
            {"round": "0126", "query": "q13", "delta": "0.019644/0.017843"},
            {"round": "0124", "query": "q18", "delta": "0.172643/0.160328"},
        ),
        "doc": "feedback/0124-sorted-merge-deferred-group-accum.md",
    },
    {
        "id": "small_build_domain_fold",
        "family": "group_domain",
        "kind": "regime",
        "title": "Small exported build domain folds exact groups in the formatter",
        "conditions": (
            ("build_rows", "<=", 1000),
            ("groups", "<=", 1024),
            ("probe_rows", ">=", 1000000),
        ),
        "lever": (
            "encode composite or row-local keys into a dense small build "
            "domain and fold the few group outputs after the generic pass"
        ),
        "expected_effect": (
            "turns a wide scan into dense sorted-merge groups without a "
            "query-specific kernel"
        ),
        "evidence": (
            {"round": "0130", "query": "q22", "delta": "0.005787/0.006309"},
            {"round": "0131", "query": "q9", "delta": "0.054524/0.051958"},
        ),
        "doc": "feedback/0131-tpch-q9-coverage.md",
    },
    {
        "id": "carried_attribute_fold",
        "family": "shape_fold",
        "kind": "regime",
        "title": "Carry small build attributes for exact formatter folds",
        "conditions": (
            ("sorted_merge", "==", 1),
            ("carried_columns", ">=", 1),
        ),
        "lever": (
            "carry the minimal build attributes needed by top-k, argmin or "
            "ordered output instead of adding a query-specific kernel"
        ),
        "expected_effect": (
            "reuses one sorted-merge probe pass while exactness still checks "
            "every carried column"
        ),
        "evidence": (
            {"round": "0116", "query": "q10", "delta": "0.051789/0.038417"},
            {"round": "0122", "query": "q18", "delta": "0.172643/0.160328"},
            {"round": "0132", "query": "q16", "delta": "tested-by-group-carry"},
        ),
        "doc": "feedback/0122-tpch-q18-coverage.md",
    },
    {
        "id": "distinct_pair_probe_count",
        "family": "anti_join_distinct",
        "kind": "regime",
        "title": "Pre-closed probe rows count exact keys or rows via COUNT",
        "conditions": (
            ("sorted_merge", "==", 1),
            ("build_predicates", "==", 0),
            ("probe_predicates", "==", 0),
            ("join_ratio", ">=", 0.9),
            ("groups_per_probe", "<=", 0.2),
        ),
        "lever": (
            "export the anti-join or presence closure into pre-closed probe "
            "rows or distinct pairs, then let the generic COUNT aggregate "
            "count one row per key"
        ),
        "expected_effect": (
            "expresses COUNT(DISTINCT ...) after an anti-join or exact "
            "qualifying-row frequency without a new kernel aggregate; raw "
            "mirrors remain the SQL oracle"
        ),
        "evidence": (
            {"round": "0132", "query": "q16", "delta": "measured-by-compare-q16"},
            {"round": "0133", "query": "q21", "delta": "measured-by-compare-q21"},
        ),
        "doc": "docs/optimization-patterns.md",
    },
    {
        "id": "small_sorted_merge_skip_block",
        "family": "admission_regime",
        "kind": "candidate",
        "title": "Tiny predicate-free sorted merges use a narrow scalar skip/match path",
        "conditions": (
            ("sorted_merge", "==", 1),
            ("build_predicates", "==", 0),
            ("probe_predicates", "==", 0),
            ("build_rows", "<=", 1024),
            ("probe_rows", "<=", 8192),
            ("skip_mask", "==", 1),
            ("probe_skip_block", "==", 0),
        ),
        "lever": (
            "admit probe_skip_block=2 with a scalar match loop instead of "
            "wide skip/match masks for tiny predicate-free sorted merges"
        ),
        "expected_effect": (
            "cuts cold single-run sorted-merge mask and dispatch overhead on "
            "small pre-closed closure joins"
        ),
        "evidence": (
            {"round": "0139", "query": "q2", "delta": "measured-by-small-merge-ab"},
            {"round": "0139", "query": "q20", "delta": "measured-by-small-merge-ab"},
            {"round": "0139", "query": "q21", "delta": "measured-by-small-merge-ab"},
        ),
        "doc": "feedback/0139-small-sorted-merge-skip-block.md",
    },
    {
        "id": "rare_dimension_closure_count",
        "family": "presence_closure",
        "kind": "regime",
        "title": "Rare carried dimension counts closed probe keys via generic COUNT",
        "conditions": (
            ("sorted_merge", "==", 1),
            ("build_predicates", "==", 0),
            ("probe_predicates", "==", 0),
            ("join_ratio", ">=", 0.9),
            ("build_rows", "<=", 1000),
            ("carried_columns", ">=", 1),
        ),
        "lever": (
            "fold correlated EXISTS/NOT EXISTS presence, nested threshold or "
            "per-part argmin closures into pre-closed probe rows or keys, join "
            "a rare carried dimension build, count rows per key with generic "
            "COUNT and apply exact output ordering in the formatter"
        ),
        "expected_effect": (
            "keeps presence, threshold or argmin closure exact including "
            "duplicate qualifying rows, distinct memberships or ties while "
            "reusing sorted-merge COUNT and carried attributes"
        ),
        "evidence": (
            {"round": "0133", "query": "q21", "delta": "measured-by-compare-q21"},
            {"round": "0134", "query": "q20", "delta": "measured-by-compare-q20"},
            {"round": "0135", "query": "q2", "delta": "measured-by-compare-q2"},
        ),
        "doc": "feedback/0135-tpch-q2-coverage.md",
    },
)

_OPS = {
    "<": lambda left, right: left < right,
    "<=": lambda left, right: left <= right,
    "==": lambda left, right: left == right,
    "!=": lambda left, right: left != right,
    ">=": lambda left, right: left >= right,
    ">": lambda left, right: left > right,
}


def _condition_holds(model, condition):
    field, op, expected = condition
    actual = model.get(field)
    if actual is None or isinstance(actual, bool) and op not in ("==", "!="):
        return False
    if isinstance(actual, bool) and isinstance(expected, int):
        actual = int(actual)
    if isinstance(expected, (int, float)) and not isinstance(expected, bool):
        if not isinstance(actual, (int, float)) or isinstance(actual, bool):
            return False
    return _OPS[op](actual, expected)


def matches(model, pattern):
    return all(_condition_holds(model, condition)
               for condition in pattern["conditions"])


def evaluate_model(model):
    """Return patterns whose declarative conditions hold for one case."""
    result = []
    for pattern in PATTERNS:
        if not matches(model, pattern):
            continue
        result.append({
            "id": pattern["id"],
            "family": pattern["family"],
            "kind": pattern["kind"],
            "title": pattern["title"],
            "lever": pattern["lever"],
            "expected_effect": pattern["expected_effect"],
            "evidence": list(pattern["evidence"]),
            "doc": pattern["doc"],
        })
    return result


def catalog():
    return [
        {
            "id": pattern["id"],
            "family": pattern["family"],
            "kind": pattern["kind"],
            "title": pattern["title"],
            "conditions": [list(condition)
                           for condition in pattern["conditions"]],
            "lever": pattern["lever"],
            "expected_effect": pattern["expected_effect"],
            "evidence": list(pattern["evidence"]),
            "doc": pattern["doc"],
        }
        for pattern in PATTERNS
    ]


def summarize_suite(hardware_models):
    """Evaluate every normalized case and aggregate per-pattern matches."""
    scenario_matches = {}
    matched_by_pattern = {}
    hypotheses = {}
    for model in hardware_models:
        scenario_id = model.get("scenario_id")
        matched = evaluate_model(model)
        if not scenario_id:
            continue
        scenario_matches[scenario_id] = [
            {"id": item["id"], "kind": item["kind"]}
            for item in matched
        ]
        for item in matched:
            matched_by_pattern.setdefault(item["id"], []).append(scenario_id)
            if item["kind"] == "candidate":
                hypotheses.setdefault(item["id"], []).append(scenario_id)
    return {
        "method": (
            "declarative per-case rules over normalized auto-bench facts; "
            "matches are hypotheses until a paired grid clears the 1% floor"
        ),
        "catalog": catalog(),
        "scenario_matches": scenario_matches,
        "matched_patterns": [
            {"id": pattern_id, "scenarios": scenarios}
            for pattern_id, scenarios in sorted(matched_by_pattern.items())
        ],
        "candidate_hypotheses": [
            {"id": pattern_id, "scenarios": scenarios}
            for pattern_id, scenarios in sorted(hypotheses.items())
        ],
    }
