"""Build an independently verified, replaceable index without editing either archive."""

import multiprocessing
import sqlite3
import sys
from contextlib import closing
from pathlib import Path

from constructions import check, verify_row


def batch(rows):
    result = []
    for row in rows:
        try:
            result.append(verify_row(row))
        except Exception as exc:
            raise ValueError(f"Reading {row[0]} {row[1]}") from exc
    return result


def build(base, path):
    check(not path.exists(), "Use a new staging path")

    def uri(name):
        return (base / "Semantics" / f"{name}.sqlite3").as_uri() + "?mode=ro"

    with (
        multiprocessing.get_context("fork").Pool(12) as pool,
        closing(
            sqlite3.connect(uri("packets"), uri=True, check_same_thread=False)
        ) as src,
        closing(sqlite3.connect(path)) as db,
    ):
        src.execute("attach ? as l", (uri("live"),))
        src.execute("attach ? as a", (uri("analytic"),))
        src.execute("pragma cache_size=-120000")
        rows = src.execute("""select r.rowid,r.w,r.mode,r.program,r.recipe,r.n,r.q,r.value,r.d,r.t,r.b,r.rank0,r.status,
         h.stream,h.w,h.d,h.t,h.b,h.rank0,z.id,p.status from reading r
         left join l.history h on h.id=r.rowid
         left join a.route z on r.status!='exact' and z.w=r.w and z.mode=r.mode
         left join a.proof p on p.id=z.id order by r.rowid""")
        db.executescript("""pragma cache_size=-260000;
        create table construction(id integer primary key,kind text,source text,surface text,mode text,value text,word text,d integer,t integer,b integer,r integer,rank text,proof integer,wire text);""")
        count = 0
        for chunk in pool.imap(batch, iter(lambda: rows.fetchmany(1500), [])):
            db.executemany(
                "insert into construction values(?,?,?,?,?,?,?,?,?,?,?,?,?,?)", chunk
            )
            count += len(chunk)
            if count % 75000 == 0:
                db.commit()
                print(count, flush=True)
        db.commit()
        check(
            count == src.execute("select count(*) from reading").fetchone()[0],
            "Incomplete readings",
        )
        print("Indexing", count, flush=True)
        db.executescript("""create unique index spelling on construction(surface,mode);
        create index reverse on construction(word);
        create index cell on construction(d,t,b,r,rank);
        create index by_value on construction(value);
        create index by_source on construction(source);
        create index by_kind on construction(kind);
        create index by_proof on construction(proof);
        create view gpu_input as select word,d,t,b,r,rank from construction;
        create table totals as select kind,count(*) n,sum(length(word)) events,max(length(word)) depth from construction group by kind;""")
        print(db.execute("select * from totals").fetchall(), flush=True)
        check(db.execute("pragma quick_check").fetchone() == ("ok",), "index integrity")


if __name__ == "__main__":
    build(Path(sys.argv[1]).resolve(), Path(sys.argv[2]))
