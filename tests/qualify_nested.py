"""Verify nested operator call programs, preserved bindings and the full graph index."""

import json
import os
import tempfile
from pathlib import Path

from lanes import OPS, bound
from worker import Session

with tempfile.TemporaryDirectory() as d:
    s = Session(Path(d))
    audit = {}
    if os.getenv("SHADOWS_GRAPH"):
        m = s.handle("atlas", "")
        assert (m["nodes"], m["edges"]) == (4226230, 4561662)
        assert sum(r["count"] * r["arity"] for r in m["matches"]) == m["edges"]
        if os.getenv("SHADOWS_TEST_GPU"):
            assert "CUDA" in m["device"]
        audit["atlas"] = m
        for r in m["matches"]:
            for index in [0, r["count"] - 1]:
                member = s.handle("member", json.dumps([r["arity"], index]))
                assert len(member["links"]) == r["arity"]
    audit["cases"] = []
    for op in OPS:
        expression = (
            "avg(" + bound(op, "3/2" if op == "arcosh" else "1/2", "3/4") + ",1)"
        )
        result = s.handle("calculate", expression)
        assert len(result["rows"]) == 4
        if os.getenv("SHADOWS_TEST_GPU"):
            assert "CUDA" in result["device"]
        for r in result["rows"]:
            for key in [r["word"], r["live"]["word"], r["value"]]:
                assert any(
                    t.get("source") == expression and t.get("lane") == r["lane"]
                    for t in s.search(key)["matches"]
                )
            audit["cases"].append(
                [expression, r["lane"], r["value"], r["distance"], result["device"]]
            )
    for n in [30, 60, 90]:
        expr = "half(" * n + "1" + ")" * n
        out = s.handle("tree", json.dumps([expr, n]))
        assert out["classes"]["stable"] and out["rows"][0]["value"] == f"1/{2**n}"
        audit[str(n)] = [
            out["classes"]["depth"],
            out["classes"]["counts"],
            out["device"],
        ]
    s.atlas.db.close() if s.atlas else None
    s.db.close()
    print(json.dumps(audit, ensure_ascii=False, indent=1))
