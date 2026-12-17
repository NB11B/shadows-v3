"""Writable incidence tables sharing the archive's construction IDs and DTBR keys."""

import json
import os
import sqlite3
import zlib
from contextlib import closing
from pathlib import Path

from engine import address
from ontology import CATALOG, construction
from values import parts

ALIASES = {"÷": "/", "-": "−", "*": "×"}


# Named references in the source crosswalk carry narrower mathematical scopes.
# They support navigation, never a claim of equivalence or proof.
REFERENCES = {
    "Addition": ("+",),
    "Multiplication": ("×",),
    "Sine and cosine": ("sin", "cos"),
    "Tangent": ("tan",),
    "Exponential": ("exp",),
    "Natural logarithm": ("ln",),
    "Unit": ("1",),
    "Negation": ("minus",),
    "Subtraction": ("−",),
    "Reciprocal": ("inv",),
    "Division": ("/",),
}


class Growth:
    def __init__(self, db):
        self.db = db
        db.executescript("""
        CREATE TABLE IF NOT EXISTS kg_receipt(id TEXT PRIMARY KEY,packet BLOB NOT NULL);
        CREATE TABLE IF NOT EXISTS kg_generated(id TEXT PRIMARY KEY,kind TEXT,op TEXT,calls INTEGER,indices TEXT,counts TEXT,distance REAL);
        CREATE TABLE IF NOT EXISTS kg_node(id TEXT PRIMARY KEY,kind TEXT,label TEXT,word TEXT);
        CREATE INDEX IF NOT EXISTS kg_word ON kg_node(word);
        CREATE INDEX IF NOT EXISTS kg_kind ON kg_node(kind);
        CREATE TABLE IF NOT EXISTS kg_edge(src TEXT,rel TEXT,dst TEXT,PRIMARY KEY(src,rel,dst));
        CREATE INDEX IF NOT EXISTS kg_reverse ON kg_edge(dst);
        CREATE TABLE IF NOT EXISTS kg_key(key TEXT,id TEXT,PRIMARY KEY(key,id));
        CREATE INDEX IF NOT EXISTS kg_key_by_id ON kg_key(id,key);
        """)
        self.bridges = {}
        self.catalog = {}
        path = os.getenv("SHADOWS_GRAPH")
        if path and Path(path).is_file():
            with closing(
                sqlite3.connect(Path(path).resolve().as_uri() + "?mode=ro", uri=True)
            ) as archive:
                names = {
                    r[0]
                    for r in archive.execute(
                        "select name from sqlite_master where type='table'"
                    )
                }
                if "crosswalk028" in names:
                    for ident, word in archive.execute(
                        "select entity_id,word from crosswalk028"
                    ):
                        if ident in CATALOG.values():
                            self.catalog[ident] = word
                if "fourview_crosswalk" in names:
                    for (
                        ident,
                        name,
                        scope,
                    ) in archive.execute("""select native_id,operator_name,scope
                         from fourview_crosswalk join canonical_nodes on node_id=native_id"""):
                        for symbol in REFERENCES.get(name, ()):
                            op = CATALOG[symbol]
                            self.bridges.setdefault(ident, []).append(
                                (op, "→", symbol, scope)
                            )
                            self.bridges.setdefault(op, []).append(
                                (ident, "←", symbol, scope)
                            )
        # Pick up receipts created before this schema or by a still-running older app.
        with db:
            db.execute(
                "create table if not exists kg_import(name text primary key, last_id integer)"
            )
            migrate = not db.execute(
                "select 1 from kg_import where name='immutable-v1'"
            ).fetchone()
            for table in ("receipts", "lanes", "trees"):
                last = db.execute(
                    "select last_id from kg_import where name=?", (table,)
                ).fetchone()
                high = last[0] if last and not migrate else 0
                for high, raw in db.execute(
                    f"select rowid,receipt from {table} where rowid>? order by rowid",
                    (high,),
                ):
                    row = json.loads(raw)
                    if (
                        row.get("outputId")
                        and db.execute(
                            "select 1 from kg_node where id=?", (row["outputId"],)
                        ).fetchone()
                    ):
                        self.preserve(row)
                        continue
                    self.add(row)
                db.execute(
                    "insert or replace into kg_import values(?,?)", (table, high)
                )
            db.execute("insert or ignore into kg_import values('immutable-v1',1)")
            for ident, word in self.catalog.items():
                if db.execute(
                    "update kg_node set word=? where id=? and word<>?",
                    (word, ident, word),
                ).rowcount:
                    db.execute(
                        "delete from kg_key where id=? and key like 'cell:%'", (ident,)
                    )
                    if word:
                        db.execute(
                            "insert or ignore into kg_key values(?,?)",
                            (self.cell_key(word), ident),
                        )

    @staticmethod
    def cell_key(word):
        return "cell:" + ",".join(str(word.count(c)) for c in "DTBR")

    def preserve(self, row):
        ident = row["outputId"]
        if self.db.execute("select 1 from kg_receipt where id=?", (ident,)).fetchone():
            return
        packet = {k: v for k, v in row.items() if k != "ontology"}
        self.db.execute(
            "insert or ignore into kg_receipt values(?,?)",
            (
                ident,
                zlib.compress(json.dumps(packet, separators=(",", ":")).encode(), 1),
            ),
        )

    def receipt(self, ident):
        hit = self.db.execute(
            "select packet from kg_receipt where id=?", (ident,)
        ).fetchone()
        if not hit:
            raise ValueError("No retained receipt for this historical output")
        row = json.loads(zlib.decompress(hit[0]))
        if row["outputId"] != ident:
            raise ValueError("Receipt identity mismatch")
        return row

    def save_tree(self, row):
        self.add(row)
        packet = json.dumps(
            {k: v for k, v in row.items() if k != "ontology"}, separators=(",", ":")
        )
        self.db.execute(
            "insert or replace into trees values(?,?,?,?,?,?)",
            (
                row["source"],
                row["lane"],
                row["word"],
                row["live"]["word"],
                row["value"],
                packet,
            ),
        )

    def addresses(self, ident, primary):
        words = [primary] if primary else []
        words.extend(
            w
            for (w,) in self.db.execute(
                "select key from kg_key where id=? and key<>? and key<>'' and key not glob '*[^DTBR]*' order by key",
                (ident, primary),
            )
        )
        return words

    def add(self, row):
        links = row.get("ontology") or construction(row)
        row["ontology"] = links
        out = links[-1]["entity"].rsplit(":", 1)[0] + ":output"
        row["outputId"] = out
        self.preserve(row)
        db = self.db
        if db.execute("select 1 from kg_node where id=?", (out,)).fetchone():
            return
        lane = row.get("lane", "exact")
        source = row["source"]
        title = f"{source} · {lane}"
        nodes = [(out, "Output", f"{title} → {row['display']}", links[-1]["word"])]
        edges = [(links[-1]["entity"], "produces", out)]
        keys = {
            (k, out)
            for k in (
                row["word"],
                row.get("live", {}).get("word"),
                row["value"],
                source,
                row["display"],
            )
            if k
        }
        if not row.get("domainError"):
            a, b = parts(row["value"], row["nodes"][-1].get("raw", row.get("raw")))
            if not b:
                keys.add((str(a), out))
        frames = {s["node"]: s["frame"] for s in row.get("segments", [])}
        for i, (item, term) in enumerate(zip(links, row["nodes"], strict=True)):
            ident = item["entity"]
            word = frames.get(i, item.get("word", ""))
            nodes.append((ident, "Term", f"{item['label']} · {title}", word))
            if term["word"]:
                keys.add((term["word"], ident))
            if term["name"] in ("π", "e", "i"):
                keys.add((term["name"], ident))
                if term["name"] == "π":
                    keys.add(("pi", ident))
            if item["parent"] is not None:
                edges.append(
                    (ident, f"input {item['port']}", links[item["parent"]]["entity"])
                )
            name = ALIASES.get(term["name"], term["name"])
            catalog = CATALOG.get(name) if word else None
            if catalog:
                nodes.append((catalog, "Operator", name, self.catalog.get(catalog, "")))
                edges.append((catalog, "instantiated by", ident))
        for word, ident in [(w, n) for n, _, _, w in nodes] + list(keys):
            if word and not set(word) - set("DTBR"):
                keys.add((self.cell_key(word), ident))
        db.executemany("insert or ignore into kg_node values(?,?,?,?)", nodes)
        db.executemany("insert or ignore into kg_edge values(?,?,?)", edges)
        db.executemany("insert or ignore into kg_key values(?,?)", keys)

    def count(self):
        return self.db.execute(
            "select count(*) from kg_node where kind='Output'"
        ).fetchone()[0]

    @staticmethod
    def item(record):
        ident, kind, label, word = record
        hit = dict(entity=ident, group=kind, label=label, binding=True)
        if word:
            hit.update(word=word)
            hit["cell"], hit["rank"] = address(word)
        return hit

    def find(self, key):
        if key == "outputs:":
            rows = self.db.execute(
                "select * from kg_node where kind='Output' order by rowid desc"
            )
        else:
            rows = self.db.execute(
                """select * from kg_node where id in
              (select id from kg_node where word=? union select id from kg_key where key=?)
              order by rowid desc""",
                (key, key),
            )
        result = []
        for r in rows:
            if key.startswith("cell:"):
                words = [
                    w for w in self.addresses(r[0], r[3]) if self.cell_key(w) == key
                ]
            elif key and not set(key) - set("DTBR"):
                words = [key]
            else:
                words = [r[3]]
            for w in words:
                hit = self.item((*r[:3], w))
                if w != r[3]:
                    hit["label"] = "Matched address · " + hit["label"]
                result.append(hit)
        return result

    def generated(self, query):
        rows = self.db.execute(
            """select n.*,g.kind,g.op,g.calls,g.indices,g.counts,g.distance
            from kg_generated g join kg_node n on g.id=n.id
            where ?='' or g.op=? or g.kind=? or cast(g.calls as text)=?
            order by g.calls desc,g.distance,n.id""",
            (query,) * 4,
        )
        hits = []
        for *record, kind, op, calls, indices, counts, distance in rows:
            hit = self.item(record)
            hit.update(
                label=f"{op} · {calls} calls · {hit['label']}", distance=distance
            )
            hits.append(hit)
        return hits

    def evidence(self, ident):
        row = self.db.execute(
            "select kind,op,calls,indices,counts,distance from kg_generated where id=?",
            (ident,),
        ).fetchone()
        if not row:
            return None
        kind, op, calls, indices, counts, distance = row
        receipt = self.receipt(ident)
        return dict(
            source=receipt["source"],
            lane=receipt["lane"],
            display=receipt["display"],
            kind=kind,
            op=op,
            calls=calls,
            indices=json.loads(indices),
            counts=json.loads(counts),
            distance=distance,
        )

    def graph(self, ident):
        r = self.db.execute("select * from kg_node where id=?", (ident,)).fetchone()
        links = []
        for target, direction, symbol, scope in self.bridges.get(ident, []):
            word = self.catalog.get(target, "")
            link = self.item(
                (target, "Scoped reference", f"{direction} {symbol} · {scope}", word)
            )
            link["edge"] = "Scoped reference"
            if (
                direction == "←"
                or self.db.execute(
                    "select 1 from kg_node where id=?", (target,)
                ).fetchone()
            ):
                links.append(link)
        if not r:
            return dict(entity=ident, focus=None, matches=links) if links else None
        for src, dst, arrow in [("src", "dst", "→"), ("dst", "src", "←")]:
            for *record, rel in self.db.execute(
                f"""select n.*,e.rel from kg_edge e
                join kg_node n on n.id=e.{dst} where e.{src}=? order by e.rel,n.rowid""",
                (ident,),
            ):
                link = self.item(record)
                link.update(
                    label=f"{arrow} {rel}   {link['label']}",
                    edge=rel,
                    group=arrow + " " + rel,
                )
                links.append(link)
        focus = self.item(r)
        focus["addresses"] = self.addresses(ident, r[3])
        focus["retained"] = bool(
            self.db.execute("select 1 from kg_receipt where id=?", (ident,)).fetchone()
        )
        projections = []
        for word in focus["addresses"]:
            cell, rank = address(word)
            projections.append(dict(word=word, cell=cell, rank=rank))
        return dict(
            entity=ident,
            projections=projections,
            focus=focus,
            matches=links,
            generation=self.evidence(ident),
        )

    def atlas(self):
        rows = []
        for word, count in self.db.execute(
            "select word,count(*) from kg_node group by word"
        ):
            cell, rank = address(word) if word else ([0] * 4, "0")
            rows.append(
                dict(
                    arity="kg:" + word,
                    word=word,
                    cell=cell,
                    rank=rank,
                    count=count,
                    group="Calculations",
                    label=f"{count} graph nodes · {word or 'literal inputs'}",
                )
            )
        refs = sum(
            len(self.bridges.get(ident, ()))
            for (ident,) in self.db.execute(
                "select id from kg_node where kind='Operator'"
            )
        )
        return (
            rows,
            sum(r["count"] for r in rows),
            self.db.execute("select count(*) from kg_edge").fetchone()[0] + refs,
        )

    def pick(self, key, i):
        if i < 0:
            raise ValueError("Invalid occurrence")
        r = self.db.execute(
            "select id from kg_node where word=? order by rowid limit 1 offset ?",
            (key[3:], i),
        ).fetchone()
        if not r:
            raise ValueError("Unknown graph occurrence")
        graph = self.graph(r[0])
        return dict(
            **graph["focus"], arity=key, occurrence=i, block=0, links=graph["matches"]
        )

    def locate(self, ident):
        row = self.db.execute(
            """select word,(select count(*) from kg_node b where b.word=a.word and b.rowid<a.rowid)
                       from kg_node a where id=?""",
            (ident,),
        ).fetchone()
        if row:
            return self.pick("kg:" + row[0], row[1])
