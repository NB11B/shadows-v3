"""Re-read every generated graph link and inverse key independently after publication."""

import json
import sqlite3
import sys
import zlib
from contextlib import closing
from math import isfinite
from pathlib import Path

from engine import unrank
from nested import prepare, recover_tree
from populate import wire_events
from values import parts


def audit(path):
    # A cursor across every primitive history would block live commits throughout
    # verification. Take a consistent SQLite snapshot and release the profile first.
    with closing(sqlite3.connect("")) as db:
        with closing(
            sqlite3.connect(path.resolve().as_uri() + "?mode=ro", uri=True)
        ) as profile:
            profile.backup(db, pages=256)
        nodes = dict(db.execute("select id,word from kg_node"))
        edges = set(db.execute("select * from kg_edge"))
        expected = set(k for (k,) in db.execute("select id from kg_generated"))
        n = len(expected)
        terms = 0
        pairs = set()
        guarded = 0
        finite = 0
        for out, packet, kind in db.execute(
            "select g.id,r.packet,g.kind from kg_generated g join kg_receipt r on r.id=g.id"
        ):
            row = json.loads(zlib.decompress(packet))
            if row["outputId"] != out:
                raise ValueError("Receipt identity mismatch")
            source, word, frame = row["source"], row["word"], row["live"]["word"]
            expected.remove(out)
            tree = recover_tree(row)
            parsed, refs, _, _ = prepare(source)
            if kind == "pair":
                child = next(i for i in tree[-1][1] if tree[i][0] != "literal")
                pairs.add(
                    (
                        tree[-1][0],
                        tree[-1][1].index(child),
                        tree[child][0],
                        row["index"],
                    )
                )
            if refs[-1] is None:
                if (
                    not row.get("domainError")
                    or row["raw"] is not None
                    or row["segments"][-1].get("continuation") != "pole"
                ):
                    raise ValueError("Missing singularity guard")
                guarded += 1
            else:
                actual = complex(*parts(row["value"], row["nodes"][-1]["raw"]))
                if not isfinite(abs(actual)) or abs(actual - refs[-1]) > 2e-6 * max(
                    1, abs(refs[-1])
                ):
                    raise ValueError("Saved numeric value disagrees with reference")
                finite += 1
            if tree != parsed or nodes[out] != frame:
                raise ValueError("Tree or graph drift")
            for loc, w in [(row, word), (row["live"], frame)]:
                if (
                    unrank(loc["cell"], loc["rank"]) != w
                    or not db.execute(
                        "select 1 from kg_key where key=? and id=?", (w, out)
                    ).fetchone()
                ):
                    raise ValueError("Missing inverse")
            prefix = out.rsplit(":", 1)[0] + ":"
            if (prefix + str(len(tree) - 1), "produces", out) not in edges:
                raise ValueError("Output edge mismatch")
            for i, (_, children, _) in enumerate(tree):
                terms += 1
                for port, child in enumerate(children, 1):
                    if (
                        prefix + str(child),
                        f"input {port}",
                        prefix + str(i),
                    ) not in edges:
                        raise ValueError("Ordered operand mismatch")
            for seg in row["segments"]:
                pos = seg["offset"]
                if (
                    nodes[prefix + str(seg["node"])] != seg["frame"]
                    or wire_events(seg["wire"])
                    != row["live"]["events"][pos : pos + seg["length"]]
                ):
                    raise ValueError("Primitive history mismatch")
        if expected or not n:
            raise ValueError("Missing generated outputs")
        return dict(
            outputs=n,
            finite=finite,
            guarded=guarded,
            primary_pair_lanes=len(pairs),
            terms=terms,
            integrity=db.execute("pragma quick_check").fetchone()[0],
        )


if __name__ == "__main__":
    print(json.dumps(audit(Path(sys.argv[1]))))
