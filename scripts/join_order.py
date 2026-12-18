#!/usr/bin/env python3
"""Cost-based join order and physical algorithm selection (DPsub-style).

Input is a JSON statistics document: table rows, per-table filter selectivity,
optional ordered key columns, and join edges with key columns and selectivity.
The planner enumerates subsets bottom-up (bushy trees) and chooses, for each
connected subset, the cheapest physical join:

    hash:        build the smaller side, probe the larger
    sorted_merge: both sides already ordered on the join key (measured Q3 path)

Cost coefficients are normalized units documented in the receipt, not a claim
of portability. The planner is a development/analysis tool; it does not execute
joins and does not change the measured kernel path.

    python3 scripts/join_order.py --stats stats.json --out plan.json
"""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

# Normalized from the measured SF1 Q3 shape: hash build ~2x probe row cost,
# ordered merge ~0.4x per input row plus 0.2x output materialization.
HASH_BUILD_COST = 2.0
HASH_PROBE_COST = 1.0
MERGE_ROW_COST = 0.4
MERGE_OUTPUT_COST = 0.2


class PlanError(ValueError):
    """Invalid statistics document."""


def validate_stats(stats: dict) -> tuple[dict, list[dict]]:
    tables = stats.get("tables")
    joins = stats.get("joins")
    if not isinstance(tables, dict) or not tables:
        raise PlanError("stats needs a non-empty tables mapping")
    if not isinstance(joins, list):
        raise PlanError("stats needs a joins list")
    clean_tables = {}
    for name, table in tables.items():
        if not isinstance(name, str) or not name:
            raise PlanError("table names must be non-empty strings")
        if not isinstance(table, dict):
            raise PlanError(f"table {name} needs an object")
        rows = table.get("rows")
        selectivity = table.get("selectivity", 1.0)
        if not isinstance(rows, int) or isinstance(rows, bool) or rows <= 0:
            raise PlanError(f"table {name} rows must be a positive integer")
        if not isinstance(selectivity, (int, float)) or isinstance(selectivity, bool) \
                or not math.isfinite(selectivity) or not 0 < selectivity <= 1:
            raise PlanError(f"table {name} selectivity must be in (0,1]")
        ordered = table.get("ordered_on", [])
        if not isinstance(ordered, list) or not all(isinstance(x, str) for x in ordered):
            raise PlanError(f"table {name} ordered_on must be a list of column names")
        clean_tables[name] = {
            "rows": rows,
            "selectivity": float(selectivity),
            "cardinality": rows * float(selectivity),
            "ordered_on": list(ordered),
        }
    clean_joins = []
    seen_edges = set()
    for edge in joins:
        if not isinstance(edge, dict):
            raise PlanError("each join edge needs an object")
        left = edge.get("left")
        right = edge.get("right")
        if left not in clean_tables or right not in clean_tables:
            raise PlanError(f"join edge references unknown table: {left}, {right}")
        if left == right:
            raise PlanError("join edge needs two distinct tables")
        selectivity = edge.get("selectivity", 1.0)
        if not isinstance(selectivity, (int, float)) or isinstance(selectivity, bool) \
                or not math.isfinite(selectivity) or not 0 < selectivity <= 1:
            raise PlanError("join selectivity must be in (0,1]")
        left_key = edge.get("left_key", "")
        right_key = edge.get("right_key", "")
        if not isinstance(left_key, str) or not isinstance(right_key, str):
            raise PlanError("join keys must be strings")
        pair = tuple(sorted((left, right)))
        if pair in seen_edges:
            raise PlanError(f"duplicate join edge for {pair}")
        seen_edges.add(pair)
        clean_joins.append({
            "left": left,
            "right": right,
            "left_key": left_key,
            "right_key": right_key,
            "selectivity": float(selectivity),
            "ordered": bool(
                left_key in clean_tables[left]["ordered_on"]
                and right_key in clean_tables[right]["ordered_on"]
            ),
        })
    if not clean_joins:
        raise PlanError("stats needs at least one join edge")
    return clean_tables, clean_joins


def edge_between(joins: list[dict], left: set[str], right: set[str]) -> dict | None:
    for edge in joins:
        a, b = edge["left"], edge["right"]
        if (a in left and b in right) or (a in right and b in left):
            return edge
    return None


def physical_costs(left_card: float, right_card: float, out_card: float,
                   ordered: bool) -> list[tuple[float, str]]:
    """Return candidate (cost, algorithm) pairs for one join step."""
    build = min(left_card, right_card)
    probe = max(left_card, right_card)
    options = [(
        HASH_BUILD_COST * build + HASH_PROBE_COST * probe,
        "hash",
    )]
    if ordered:
        options.append((
            MERGE_ROW_COST * (left_card + right_card) +
            MERGE_OUTPUT_COST * out_card,
            "sorted_merge",
        ))
    return options


def plan_join_order(stats: dict) -> dict:
    tables, joins = validate_stats(stats)
    names = sorted(tables)
    index = {name: i for i, name in enumerate(names)}
    adjacency = {name: set() for name in names}
    for edge in joins:
        adjacency[edge["left"]].add(edge["right"])
        adjacency[edge["right"]].add(edge["left"])
    # Connectivity admission: a disconnected join graph cannot be planned.
    seen = {names[0]}
    stack = [names[0]]
    while stack:
        current = stack.pop()
        for neighbor in adjacency[current]:
            if neighbor not in seen:
                seen.add(neighbor)
                stack.append(neighbor)
    if seen != set(names):
        raise PlanError("join graph is disconnected")

    full = (1 << len(names)) - 1
    best: dict[int, dict] = {}
    for i, name in enumerate(names):
        table = tables[name]
        best[1 << i] = {
            "cost": 0.0,
            "cardinality": table["cardinality"],
            "tables": [name],
            "plan": {"op": "scan", "table": name,
                     "cardinality": table["cardinality"],
                     "rows": table["rows"], "selectivity": table["selectivity"]},
            "signature": f"scan:{name}",
        }
    for size in range(2, len(names) + 1):
        for subset in range(1, full + 1):
            if bin(subset).count("1") != size:
                continue
            left_bits = (subset - 1) & subset
            best_choice = None
            while left_bits:
                right_bits = subset ^ left_bits
                if right_bits and left_bits < right_bits and \
                        left_bits in best and right_bits in best:
                    left_names = set(best[left_bits]["tables"])
                    right_names = set(best[right_bits]["tables"])
                    edge = edge_between(joins, left_names, right_names)
                    if edge is not None:
                        left_card = best[left_bits]["cardinality"]
                        right_card = best[right_bits]["cardinality"]
                        out_card = max(1.0, left_card * right_card * edge["selectivity"])
                        for cost, algorithm in physical_costs(
                                left_card, right_card, out_card, edge["ordered"]):
                            total = best[left_bits]["cost"] + best[right_bits]["cost"] + cost
                            choice = {
                                "cost": total,
                                "cardinality": out_card,
                                "tables": sorted(left_names | right_names),
                                "plan": {
                                    "op": "join",
                                    "algorithm": algorithm,
                                    "edge": f"{edge['left']}.{edge['left_key']}="
                                            f"{edge['right']}.{edge['right_key']}",
                                    "selectivity": edge["selectivity"],
                                    "cardinality": out_card,
                                    "left": best[left_bits]["plan"],
                                    "right": best[right_bits]["plan"],
                                },
                                "signature": (
                                    f"{algorithm}({best[left_bits]['signature']},"
                                    f"{best[right_bits]['signature']})"
                                ),
                            }
                            if best_choice is None or \
                                    (total, choice["signature"]) < \
                                    (best_choice["cost"], best_choice["signature"]):
                                best_choice = choice
                left_bits = (left_bits - 1) & subset
            if best_choice is not None:
                best[subset] = best_choice
    if full not in best:
        raise PlanError("no connected join order covers every table")
    winner = best[full]
    return {
        "schema": 1,
        "tool": "join_order",
        "cost_model": {
            "hash_build": HASH_BUILD_COST,
            "hash_probe": HASH_PROBE_COST,
            "merge_row": MERGE_ROW_COST,
            "merge_output": MERGE_OUTPUT_COST,
            "units": "normalized row-cost units calibrated on Q3 SF1 measurements",
        },
        "cost": winner["cost"],
        "cardinality": winner["cardinality"],
        "tables": winner["tables"],
        "signature": winner["signature"],
        "plan": winner["plan"],
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--stats", required=True)
    parser.add_argument("--out")
    args = parser.parse_args()
    try:
        stats = json.loads(Path(args.stats).read_text())
        plan = plan_join_order(stats)
    except (OSError, ValueError) as error:
        raise SystemExit(f"join-order: {error}")
    text = json.dumps(plan, indent=2, sort_keys=True) + "\n"
    if args.out:
        Path(args.out).write_text(text)
    else:
        print(text, end="")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
