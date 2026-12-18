#!/usr/bin/env python3
"""Unit tests for the cost-based join order planner."""

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "scripts"))

from join_order import PlanError, plan_join_order  # noqa: E402


def q3_stats(ordered: bool) -> dict:
    orders_ordered = ["o_orderkey"] if ordered else []
    lineitem_ordered = ["l_orderkey"] if ordered else []
    return {
        "tables": {
            "orders": {
                "rows": 1_500_000,
                "selectivity": 0.5156,
                "ordered_on": orders_ordered,
            },
            "lineitem": {
                "rows": 6_001_215,
                "selectivity": 0.5156,
                "ordered_on": lineitem_ordered,
            },
        },
        "joins": [{
            "left": "orders",
            "right": "lineitem",
            "left_key": "o_orderkey",
            "right_key": "l_orderkey",
            "selectivity": 151_291 / (773_400 * 3_094_226),
        }],
    }


def test_ordered_q3_chooses_sorted_merge():
    plan = plan_join_order(q3_stats(ordered=True))
    assert plan["plan"]["algorithm"] == "sorted_merge", plan
    assert plan["plan"]["left"].get("algorithm") != "hash"
    assert plan["signature"].startswith("sorted_merge("), plan


def test_unordered_q3_chooses_hash():
    plan = plan_join_order(q3_stats(ordered=False))
    assert plan["plan"]["algorithm"] == "hash", plan
    assert plan["signature"].startswith("hash("), plan


def test_three_way_star_joins_small_dimension_first():
    stats = {
        "tables": {
            "customer": {"rows": 150_000, "selectivity": 0.005},
            "orders": {"rows": 1_500_000, "selectivity": 0.5156},
            "lineitem": {"rows": 6_001_215, "selectivity": 0.5156},
        },
        "joins": [
            {"left": "customer", "right": "orders",
             "left_key": "c_custkey", "right_key": "o_custkey",
             "selectivity": 1.3e-5},
            {"left": "orders", "right": "lineitem",
             "left_key": "o_orderkey", "right_key": "l_orderkey",
             "selectivity": 1.3e-6},
        ],
    }
    plan = plan_join_order(stats)
    assert plan["plan"]["op"] == "join"
    left = plan["plan"]["left"]
    right = plan["plan"]["right"]
    scans = [node for node in (left, right) if node["op"] == "scan"]
    joins = [node for node in (left, right) if node["op"] == "join"]
    assert len(scans) == 1 and scans[0]["table"] == "lineitem", plan
    assert len(joins) == 1, plan
    sub = joins[0]
    subtables = {sub["left"]["table"], sub["right"]["table"]}
    assert subtables == {"customer", "orders"}, plan
    assert plan["cost"] > 0 and plan["cardinality"] >= 1


def test_disconnected_graph_rejected():
    stats = q3_stats(True)
    stats["tables"]["extra"] = {"rows": 10, "selectivity": 1.0}
    try:
        plan_join_order(stats)
    except PlanError as error:
        assert "disconnected" in str(error)
    else:
        raise AssertionError("disconnected join graph was accepted")


def test_invalid_selectivity_rejected():
    stats = q3_stats(True)
    stats["tables"]["orders"]["selectivity"] = 0
    try:
        plan_join_order(stats)
    except PlanError as error:
        assert "selectivity" in str(error)
    else:
        raise AssertionError("zero selectivity was accepted")


def main():
    tests = [value for name, value in sorted(globals().items())
             if name.startswith("test_") and callable(value)]
    for test in tests:
        test()
    print(f"join order: {len(tests)} tests passed")


if __name__ == "__main__":
    main()
