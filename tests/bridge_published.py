"""Keep historical meaning and alternate grammar readings separate."""

import json
import sqlite3
import sys
import zlib
from contextlib import closing
from fractions import Fraction
from pathlib import Path

import grammar as g
import history
from constructions import location, program, verify_row


def bridge(path, base):
    with closing(sqlite3.connect(path, uri=True)) as db, db:
        db.execute(
            "attach ? as graph", ((base / "SHADOWS.sqlite3").as_uri() + "?mode=ro",)
        )
        db.execute(
            "attach ? as sp",
            ((base / "Semantics/spatial.sqlite3").as_uri() + "?mode=ro",),
        )
        db.execute(
            "create table published(subject text,id integer,role text,label text,primary key(subject,id)) without rowid"
        )
        db.execute("create index by_reading on published(id)")
        db.execute(
            "create table extra(id integer primary key,program blob,recipe blob,stream blob,result text,certificate blob)"
        )
        rows = db.execute("""select e.subject,e.word,e.expression,r.mode,r.status,r.value,r.history,r.certificate
        from graph.equations e join sp.resolved r on r.entity_id=e.subject
        where e.role='published' order by e.subject,r.mode""").fetchall()
        for subject, w, label, mode, status, value, raw, cert in rows:
            found = db.execute(
                "select id,value from construction where surface=? and mode=?",
                (w, mode),
            ).fetchone()
            if found:
                rid, exact = found
                if status == "exact" and value != exact:
                    raise ValueError("Published arithmetic mismatch")
            else:
                rid = db.execute("select max(id)+1 from construction").fetchone()[0]
                tree = g.parse(w, mode)
                code = program(tree)
                if raw is not None:
                    recipe = history.compile_term(tree)
                    n, q, live, _, _ = history.decode(raw)
                    cell, k = location(live)
                    rw = recipe.translate(None, b"UE").decode()
                    rc, rk = location(rw)
                    packet = (
                        rid,
                        w,
                        mode,
                        code,
                        recipe,
                        n,
                        q,
                        value,
                        *rc[:3],
                        rk,
                        "exact",
                        raw,
                        live,
                        *cell[:3],
                        k,
                        None,
                        None,
                    )
                    db.execute(
                        "insert into projection values(?,?,?,?,?,?,?,?,?)",
                        (rid, "recipe", rw, *rc, rk, None),
                    )
                else:
                    if not cert or status != "enclosure":
                        raise ValueError("Missing certificate")
                    zlib.decompress(cert)
                    box = json.loads(value)
                    for part in ("real", "imag"):
                        lo, hi = map(Fraction, box[part])
                        if lo > hi:
                            raise ValueError("Inverted bounds")
                    recipe = None
                    packet = (
                        rid,
                        w,
                        mode,
                        code,
                        None,
                        None,
                        None,
                        None,
                        None,
                        None,
                        None,
                        None,
                        "symbolic",
                        None,
                        None,
                        None,
                        None,
                        None,
                        None,
                        -rid,
                        "certified",
                    )
                entry = verify_row(packet)
                db.execute(
                    "insert into construction values(?,?,?,?,?,?,?,?,?,?,?,?,?,?)",
                    entry,
                )
                cell, k = location(w)
                db.execute(
                    "insert into projection values(?,?,?,?,?,?,?,?,?)",
                    (rid, "surface", w, *cell, k, tree.name),
                )
                db.execute(
                    "insert into extra values(?,?,?,?,?,?)",
                    (rid, code, recipe, raw, value, cert),
                )
            db.execute(
                "insert into published values(?,?,?,?)", (subject, rid, status, label)
            )
        db.execute("delete from totals")
        db.execute(
            "insert into totals select kind,count(*),sum(length(word)),max(length(word)) from construction group by kind"
        )
        print(
            db.execute(
                'select count(distinct subject),sum(role="alternate") from published'
            ).fetchone(),
            db.execute("select * from totals").fetchall(),
            db.execute("select count(*) from addresses").fetchone(),
        )


if __name__ == "__main__":
    bridge(sys.argv[1], Path(sys.argv[2]).resolve())
