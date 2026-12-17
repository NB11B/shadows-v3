"""All 432 finite lane cases through the installed protocol, in an isolated profile."""

import json
import os
import tempfile
from pathlib import Path

from lanes import OPS, parse_call
from worker import Session

with tempfile.TemporaryDirectory() as temp:
    s = Session(Path(temp))
    cases = []
    for op in OPS:
        for x, y in zip(
            ["3/2", "5/4", "7/4"] if op == "arcosh" else ["1/2", "1/3", "2/3"],
            ["3/4", "2/3", "5/6"],
        ):
            out = s.handle("lanes", json.dumps([op, x, y]))
            assert len(out["rows"]) == 4
            if os.getenv("SHADOWS_TEST_GPU"):
                assert out["device"] == "CUDA inverse · 8/8", out["device"]
            for row in out["rows"]:
                assert parse_call(row["source"])[0] == op
                for key in [row["word"], row["live"]["word"], row["value"]]:
                    assert any(
                        h.get("operator") == op
                        and h.get("lane") == row["lane"]
                        and h.get("x") == x
                        and h.get("y") == y
                        for h in s.search(key)["matches"]
                    ), (key, op, x, y)
                cases.append(
                    [
                        op,
                        row["lane"],
                        x,
                        y,
                        row["value"],
                        row["distance"],
                        out["device"],
                    ]
                )
    assert len(cases) == 432
    print(json.dumps(cases, ensure_ascii=False))
    s.db.close()
