#!/usr/bin/env python3
"""Validate the capability reuse ledger against real source symbols.

This prevents the advisor/runtime from claiming a legacy capability is reused in
the full-chain lane without an actual consumer call.
"""
from __future__ import annotations

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
REGISTRY = ROOT / "docs/models/optimization-advisor/capabilities.json"


def main() -> int:
    doc = json.loads(REGISTRY.read_text())
    assert doc.get("schema_version") == 1, "schema_version must be 1"
    capabilities = doc.get("capabilities")
    assert isinstance(capabilities, list) and capabilities, "capabilities required"
    seen = set()
    reused = 0
    legacy = 0
    for cap in capabilities:
        cid = cap["id"]
        assert cid not in seen, f"duplicate capability id: {cid}"
        seen.add(cid)
        for key in ("engine", "kind", "implementation", "status", "evidence"):
            assert cap.get(key), f"{cid}: missing {key}"
        impl = ROOT / cap["implementation"]
        assert impl.is_file(), f"{cid}: missing implementation {impl}"
        evidence = ROOT / cap["evidence"]
        assert evidence.is_file(), f"{cid}: missing evidence {evidence}"
        text = impl.read_text()
        entries = cap.get("entrypoints") or []
        assert entries, f"{cid}: entrypoints required"
        for entry in entries:
            assert entry in text, f"{cid}: {entry} not found in {impl}"
        if cap["status"] == "reused_in_fullchain":
            reused += 1
            consumer = cap.get("fullchain_consumer")
            assert consumer, f"{cid}: reused capability needs fullchain_consumer"
            consumer_path = ROOT / consumer
            assert consumer_path.is_file(), f"{cid}: missing consumer {consumer}"
            ctext = consumer_path.read_text()
            for entry in entries:
                assert entry in ctext, f"{cid}: consumer {consumer} does not call {entry}"
            for entry in cap.get("additional_entrypoints", []):
                assert entry in ctext, f"{cid}: consumer {consumer} does not call {entry}"
                assert any(
                    entry in source.read_text()
                    for source in (ROOT / "src").glob("aigen_flow*.c")
                ), f"{cid}: {entry} not implemented in flow sources"
        if cap["status"] == "legacy_only":
            legacy += 1
            assert cap.get("fullchain_consumer") is None, f"{cid}: legacy_only cannot claim fullchain consumer"
    assert reused >= 1, "at least one legacy/shared capability must be reused in fullchain"
    assert legacy >= 1, "registry must honestly record remaining legacy-only capabilities"
    print(f"capability registry ok: {len(capabilities)} capabilities, {reused} reused_in_fullchain, {legacy} legacy_only")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
