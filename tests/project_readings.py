"""Add reversible spellings and signed recipes to the execution index."""

import multiprocessing
import sqlite3
import sys
from contextlib import closing
from pathlib import Path

from constructions import check, location, unrank


def expand(batch):
    out = []
    for rid, surface, recipe, op in batch:
        for role, word in [
            ("surface", surface),
            ("recipe", recipe.translate(None, b"UE").decode() if recipe else None),
        ]:
            if word is None:
                continue
            cell, rank = location(word)
            check((unrank(cell, rank) if word else "") == word, "Address mismatch")
            out.append(
                (rid, role, word, *cell, rank, op if role == "surface" else None)
            )
    return out


def run(path, base):
    with (
        multiprocessing.get_context("fork").Pool(10) as pool,
        closing(
            sqlite3.connect(
                (base / "Semantics/packets.sqlite3").as_uri() + "?mode=ro",
                uri=True,
                check_same_thread=False,
            )
        ) as src,
        closing(sqlite3.connect(path)) as db,
    ):
        rows = src.execute("select rowid,w,recipe,operator from reading order by rowid")
        db.executescript("""pragma cache_size=-260000;
        create table projection(id integer,role text,word text,d,t,b,r,rank,op,primary key(id,role)) without rowid;""")
        for batch in pool.imap(expand, iter(lambda: rows.fetchmany(3000), [])):
            db.executemany("insert into projection values(?,?,?,?,?,?,?,?,?)", batch)
        db.commit()
        db.executescript("""create index projection_word on projection(word);
        create index projection_cell on projection(d,t,b,r);
        create index instances on projection(op) where op is not null;
        create view addresses as select id,'execution' as role,word,d,t,b,r,rank from construction union all select id,role,word,d,t,b,r,rank from projection;
        drop view gpu_input;
        create view gpu_input as select word,d,t,b,r,rank from addresses;""")
        print(
            db.execute(
                "select role,count(*),max(length(word)) from addresses group by role"
            ).fetchall()
        )
        check(db.execute("pragma quick_check").fetchone() == ("ok",), "integrity")


if __name__ == "__main__":
    run(Path(sys.argv[1]), Path(sys.argv[2]).resolve())
