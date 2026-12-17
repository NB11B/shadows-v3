"""Exhaustive incidence inverse, including empty roots and multi-block targets."""

import json
import os
import sqlite3
import subprocess
import tempfile
from contextlib import closing
from fractions import Fraction
from pathlib import Path

import codec
import numpy as np
from atlas import Atlas
from engine import ROOT, address
from predictor import rank_candidates


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def replay(k, word, wire):
    steps = codec.decode_addressed_wire(wire) if k else ()
    require(
        "".join(s.op for s in steps) == word
        and (not k or codec.encode_addressed_wire(steps) == wire),
        "frame codec",
    )
    expected = (
        [("D", 2 * i, ()) for i in range(k + 1)]
        + [("B", 2 * k, (2 * i - 1,)) for i in range(k, 0, -1)]
        + [("R", 2 * i, ()) for i in range(k, -1, -1)]
        if k
        else []
    )
    require(
        [
            (s.op, s.owner if s.op == "B" else s.target, tuple(s.endpoints))
            for s in steps
        ]
        == expected,
        "port ordering",
    )
    code = ["int main(void){", "print(dt_init(1));"]
    for op, p, ends in expected:
        if op == "R":
            ends = (p + 1, p + 2)
        for end in ends:
            code.append(f"print(dt_add({end}));")
        code.append(f"print({op}({p}));")
    code.append("print(dt_clock());print(dt_state(0));return 0;}")
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "frame.cprime"
        src.write_text("\n".join(code))
        exe = src.with_suffix("")
        subprocess.run(
            [ROOT / "build/cprime/bin/cprime", "--dtbr", src, "-o", exe],
            cwd=tmp,
            check=True,
        )
        got = subprocess.check_output([exe], cwd=tmp, text=True).splitlines()
        require(
            list(map(Fraction, got)) == [1] * (len(code) - 2) + [len(steps), 0],
            f"Cprime frame {k}",
        )


def verify(a):
    sql = a.db.execute
    sql("pragma cache_size=-700000")
    sql("pragma ix.cache_size=-300000")
    require(a.device == "CUDA incidence", "CUDA required")
    rows = a.rows
    for r in rows:
        k = r["arity"]
        wire = (
            sql("select addressed from ix.frame where k=?", (k,)).fetchone()[0]
            if k
            else ""
        )
        require(
            (address(r["word"]) if k else ([0] * 4, "0")) == (r["cell"], r["rank"]),
            "rank",
        )
        replay(k, r["word"], wire)
    scored = rank_candidates([r for r in rows if r["arity"]])
    require(all(np.isfinite(r["distance"]) for r in scored), "JEPA distance")
    print("Cprime and JEPA checked", len(rows), flush=True)
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "frames.db"
        with closing(sqlite3.connect(path, uri=True)) as db:
            db.execute(
                "create table frames(w,d,t,b,r,rank_decimal,k integer primary key)"
            )
            db.executemany(
                "insert into frames values(?,?,?,?,?,?,?)",
                [
                    (r["word"], *r["cell"], r["rank"], r["arity"])
                    for r in scored + [r for r in rows if r["arity"] == 0]
                ],
            )
            db.execute(
                "attach ? as ix",
                (
                    (
                        Path(os.environ["SHADOWS_GRAPH"]).resolve().parent
                        / "Closure/incidence.sqlite3"
                    ).as_uri()
                    + "?mode=ro",
                ),
            )
            db.execute("create table targets as select target,arity from ix.binding")
            db.executescript("""create view gpu_input as with recursive blocks(target,remaining) as (
            select target,arity from targets union all select target,remaining-16 from blocks where remaining>16)
            select w,d,t,b,r,rank_decimal from blocks join frames on k=min(16,remaining);""")
            db.commit()
        gpu = json.loads(
            subprocess.check_output(
                [ROOT / "build/inverse", path, str(len(a.keys))], text=True
            )
        )
        require(gpu["errors"] == 0 and gpu["rows"] == len(a.keys), "GPU inverse")
    print(gpu, flush=True)
    degree = np.fromiter(
        (v for (v,) in sql("select arity from ix.binding order by target")),
        dtype=np.int64,
    )
    payload = (
        a.nodes.to_bytes(4, "little")
        + degree.astype("<u4").tobytes()
        + a.keys.astype("<u4").tobytes()
    )
    directory = json.loads(
        subprocess.check_output([ROOT / "build/atlas", "--inverse"], input=payload)
    )
    require(
        directory == dict(targets=a.nodes, blocks=len(a.keys), errors=0),
        "CUDA directory inversion",
    )
    print(directory, flush=True)
    # Negative control. Swapping two equal-arity occurrences preserves counts
    # and DTBR words but must fail the independent CUDA directory check.
    wrong = a.keys.copy()
    start = int(a.offset[int(a.counts.argmax())])
    wrong[[start, start + 1]] = wrong[[start + 1, start]]
    control = subprocess.run(
        [ROOT / "build/atlas", "--inverse"],
        input=payload[: 4 + 4 * a.nodes] + wrong.astype("<u4").tobytes(),
        capture_output=True,
    )
    require(
        control.returncode == 1 and json.loads(control.stdout)["errors"] > 0,
        "CUDA failed to detect swapped occurrences",
    )
    starts = np.cumsum(np.maximum(1, (degree + 15) // 16)) - np.maximum(
        1, (degree + 15) // 16
    )
    seen = np.zeros(len(a.keys), dtype=bool)
    for r in rows:
        k = r["arity"]
        start = int(a.offset[k])
        keys = a.keys[start : start + r["count"]]
        t = keys[:, 0].astype(np.int64) - 1
        b = keys[:, 1].astype(np.int64)
        require(
            np.all((t >= 0) & (t < a.nodes))
            and np.all((b == 0) | (16 * b < degree[t])),
            "invalid block",
        )
        require(np.all(np.minimum(16, degree[t] - 16 * b) == k), "arity mismatch")
        pos = np.searchsorted(keys[:, 0], keys[:, 0]) + (b if k == 16 else 0)
        require(np.array_equal(pos, np.arange(len(keys))), "occurrence round trip")
        seen[starts[t] + b] = True
    require(seen.all(), "missing target/block")
    print("All block inverses checked", flush=True)
    require(
        sql(
            "select count(*) from ix.binding b join canonical_nodes n on n.rowid=b.target where n.node_id is not null"
        ).fetchone()[0]
        == a.nodes,
        "target mismatch",
    )
    # Unique (target, ordinal) and edge indices plus cardinality make this a bijection.
    matched = sql("""select count(*) from ix.port p
    join canonical_edges e on e.rowid=p.edge
    join canonical_nodes s on s.rowid=p.source
    join canonical_nodes t on t.rowid=p.target
    join ix.binding b on b.target=p.target
    where s.node_id=e.source_id and t.node_id=e.target_id and e.edge_type=p.kind
    and e.edge_id is not null and p.ordinal>=0 and p.ordinal<b.arity
    and (p.ordinal/16)*16+p.ordinal%16=p.ordinal""").fetchone()[0]
    require(matched == a.edges, "edge inverse")
    require(
        not sql("""select 1 from ix.port p
        join ix.port prev on prev.target=p.target and prev.ordinal=p.ordinal-1
        join canonical_edges e on e.rowid=p.edge
        join canonical_edges prior on prior.rowid=prev.edge
        where p.ordinal>0 and prior.edge_id>=e.edge_id limit 1""").fetchone(),
        "canonical edge order",
    )
    for q, n in [
        ("select count(distinct node_id) from canonical_nodes", a.nodes),
        ("select count(distinct edge_id) from canonical_edges", a.edges),
        ("select count(distinct edge) from ix.port", a.edges),
    ]:
        require(sql(q).fetchone()[0] == n, "duplicate ID")
    require(
        not sql(
            "select 1 from canonical_edges e join canonical_nodes n on n.node_id=e.edge_id limit 1"
        ).fetchone(),
        "ambiguous ID",
    )
    return dict(
        nodes=a.nodes,
        edges=matched,
        blocks=len(a.keys),
        empty=int(a.counts[0]),
        gpu=gpu,
        directory=directory,
        negative_control="swapped occurrences rejected",
        canonical_edge_order=True,
        cprime_frames=len(rows),
        jepa_scored=len(scored),
        frames=rows,
    )


if __name__ == "__main__":
    atlas = Atlas(os.environ["SHADOWS_GRAPH"])
    with closing(atlas.db):
        result = verify(atlas)
    print(json.dumps(result))
