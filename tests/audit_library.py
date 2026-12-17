"""Reconcile archive references, native signed readouts and interval derivations."""

import hashlib
import json
import subprocess
import sys
import tempfile
import zlib
from concurrent.futures import ThreadPoolExecutor
from contextlib import closing
from fractions import Fraction
from pathlib import Path

import codec
import history
from constructions import Library, check, interval
from engine import ROOT


def native(data):
    rid, n, q, value, wire, raw = data
    a, b, w, ports, events = history.decode(raw, True)
    check(
        (n, q) == (a, b) and Fraction(*map(int, value.split("/"))) == Fraction(n, q),
        "Signed pair",
    )
    steps = codec.decode_addressed_wire(wire) if wire else ()
    check(
        events
        == [
            [s.op, s.owner, list(s.endpoints)] if s.op == "B" else [s.op, s.target]
            for s in steps
        ],
        "Native wire",
    )
    labels = list(ports)
    code = ["int main(void){", f"print(dt_init({len(ports)}));"]
    for op, p, *ends in events:
        if op == "B":
            for v in ends[0]:
                code.append(f"print(dt_add({v}));")
        else:
            labels.extend([labels[p]] * (2 if op == "D" else 3))
        code.append(f"print({op}({p}));")
    count = len(code) - 1
    code.append("ratio a=0;ratio b=0;ratio c=0;ratio d=0;")
    for i, x in enumerate(labels):
        v = "abcd"[x]
        code.append(f"if(dt_state({i})==0){{{v}={v}+1;}}")
    code.append("print(dt_clock());print(a-b);print(c-d);print((a-b)/(c-d));return 0;}")
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "signed.cprime"
        src.write_text("\n".join(code))
        exe = src.with_suffix("")
        subprocess.run(
            [ROOT / "build/cprime/bin/cprime", "--dtbr", src, "-o", exe],
            cwd=tmp,
            check=True,
        )
        got = subprocess.check_output([exe], cwd=tmp, text=True).splitlines()
        check(
            [Fraction(*map(int, v.split("/"))) for v in got]
            == [1] * count + [len(w), n, q, Fraction(n, q)],
            f"Cprime pair {rid}",
        )
    return n, q


def audit(graph):
    lib = Library(graph)
    with closing(lib.db) as db:
        sql = db.execute
        entries = [
            json.loads(s)
            for s in (graph.parent / "Semantics/cprime.jsonl").read_text().splitlines()
        ]
        jobs = [
            (
                *row,
                sql("select stream from h.history where id=?", (row[0],)).fetchone()[0],
            )
            for row in entries
        ]
        with ThreadPoolExecutor(10) as pool:
            pairs = set(pool.map(native, jobs))
        check(
            pairs
            == set(sql("select distinct n,q from pk.reading where status='exact'")),
            "Incomplete native pairs",
        )
        digest = hashlib.sha256
        steps = 0
        args = 0
        for idx, op, u, v, cert, result, bits, arity, signature in sql(
            "select * from dag.step order by id"
        ):
            kids = [k for k in (u, v) if k is not None]
            edges = list(
                sql(
                    "select position,child from dag.argument where parent=? order by position",
                    (idx,),
                )
            )
            check(
                all(0 < k < idx for k in kids)
                and len(kids) == arity
                and edges == list(enumerate(kids)),
                "DAG drift",
            )
            data = [
                op,
                kids,
                bits,
                digest(cert).hexdigest(),
                digest(result).hexdigest(),
            ]
            check(
                digest(
                    zlib.compress(json.dumps(data, separators=(",", ":")).encode(), 3)
                ).hexdigest()
                == signature,
                "Step digest",
            )
            steps += 1
            args += arity
        roots = 0
        for (blob,) in sql(
            "select s.result from dag.root r join dag.step s on s.id=r.step join a.proof p on p.id=r.id and p.result=s.result"
        ):
            interval(blob)
            roots += 1
        check(
            roots == sql("select count(*) from dag.root").fetchone()[0],
            "Certificate mismatch",
        )
        for kind, table in [
            ("interval", "root"),
            ("input", "free_input"),
            ("guard", "domain"),
        ]:
            check(
                sql(
                    f"select count(*) from construction c where kind=? and (c.proof<0 or c.proof in (select id from dag.{table}))",
                    (kind,),
                ).fetchone()[0]
                == lib.counts[kind],
                "Unbound " + kind,
            )
        extra = sql("select id from extra").fetchall()
        for (i,) in extra:
            lib.receipt(f"math:{i}")
        check(
            not sql(
                "select 1 from published p left join construction c on p.id=c.id where c.id is null"
            ).fetchone(),
            "Broken spatial link",
        )
        published = sql(
            "select count(distinct e.subject) from snapshot.equations e join construction c indexed by spelling on c.surface=e.word and c.value=e.value join snapshot.sh_wire_spatial_nodes s on s.entity_id=e.subject where role='published'"
        ).fetchone()[0]
        print(
            json.dumps(
                dict(
                    readings=lib.counts,
                    projections=sql(
                        "select count(distinct word) from construction"
                    ).fetchone()[0],
                    events=dict(sql("select kind,events from totals")),
                    native_signed_pairs=len(pairs),
                    derivation_steps=steps,
                    ordered_arguments=args,
                    certificate_roots=roots,
                    same_value_spatial_matches=published,
                    published_bindings=sql(
                        "select count(distinct subject) from published where role!='alternate'"
                    ).fetchone()[0],
                    additional_readings=len(extra),
                    address_rows=sql("select count(*) from addresses").fetchone()[0],
                ),
                indent=2,
            )
        )


if __name__ == "__main__":
    audit(Path(sys.argv[1]).resolve())
