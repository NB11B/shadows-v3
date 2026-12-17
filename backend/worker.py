"""Private JSON-lines protocol. The GUI serializes requests on a worker process."""

import json
import os
import sqlite3
import sys
from contextlib import closing
from pathlib import Path

from engine import (
    MAP,
    STUDY,
    address,
    calculate,
    decode,
    g,
    record,
    solve,
    unrank,
    verify,
)


class Session:
    def __init__(self, folder):
        folder.mkdir(parents=True, exist_ok=True)
        self.db = sqlite3.connect(folder / "receipts.db")
        self.db.execute("""CREATE TABLE IF NOT EXISTS receipts(
            word TEXT PRIMARY KEY, source TEXT, value TEXT, receipt TEXT,
            created TEXT DEFAULT CURRENT_TIMESTAMP)""")
        self.db.execute("CREATE INDEX IF NOT EXISTS by_value ON receipts(value)")
        self.db.execute(
            "CREATE INDEX IF NOT EXISTS by_history ON receipts(json_extract(receipt, '$.live.word'))"
        )
        self.db.execute("""CREATE TABLE IF NOT EXISTS lanes(
            op TEXT, lane TEXT, x TEXT, y TEXT, value TEXT, surface TEXT, frame TEXT,
            distance REAL, receipt TEXT, PRIMARY KEY(op,lane,x,y))""")
        for field in ("value", "surface", "frame"):
            self.db.execute(
                f"CREATE INDEX IF NOT EXISTS lane_{field} ON lanes({field})"
            )
        self.atlas = None
        self.db.execute(
            """create table if not exists trees(source,lane,word,frame,value,receipt,primary key(source,lane))"""
        )
        for field in ("word", "frame", "value"):
            self.db.execute(
                f"CREATE INDEX IF NOT EXISTS tree_{field} ON trees({field})"
            )
        from constructions import Library
        from growth import Growth

        self.library = Library(os.getenv("SHADOWS_GRAPH"))

        self.graph = Growth(self.db)
        self.pending = {}

    def remember(self, rows):
        with self.db:
            for row in rows:
                self.graph.add(row)
            self.db.executemany(
                "INSERT OR IGNORE INTO receipts(word,source,value,receipt) VALUES(?,?,?,?)",
                [(r["word"], r["source"], r["value"], json.dumps(r)) for r in rows],
            )

    @staticmethod
    def is_tree(arg):
        from lanes import parse_call

        if not any(c.isalpha() or c == "^" for c in arg):
            return (
                len(arg) > 256
                or arg.count("(") > 24
                or sum(arg.count(c) for c in "+-*/×÷−") > 25
            )
        try:
            call = parse_call(arg)
        except ValueError:
            return True
        if not call:
            return True
        import re

        return any(not re.fullmatch(r"[+-]?\d+(?:/\d+|\.\d+)?", v) for v in call[1:])

    def handle(self, op, arg):
        from ontology import construction

        result = self._dispatch(op, arg)
        for row in result.get("rows", result.get("matches", [result])):
            if isinstance(row.get("nodes"), list):
                if "ontology" not in row:
                    row["ontology"] = construction(row)
        result["outputs"] = len(MAP["outputs"]) + self.graph.count()
        result["readingCounts"] = self.library.counts
        result["proofCount"] = len(MAP["outputs"])
        result["generatedCount"] = self.db.execute(
            "select count(*) from kg_generated"
        ).fetchone()[0]
        return result

    def _dispatch(self, op, arg):
        if op in ("atlas", "member", "locate"):
            from atlas import Atlas

            if op == "locate":
                if self.library.db and arg.strip().startswith("math:"):
                    return self.library.locate(arg.strip())
                hit = self.graph.locate(arg.strip())
                if hit:
                    return hit
            if op == "member":
                key, i = json.loads(arg)
                if isinstance(key, str) and key.startswith("mathcell:"):
                    return self.library.pick(key, i)
                if isinstance(key, str) and key.startswith("kg:"):
                    return self.graph.pick(key, i)
            if op == "atlas" and not os.getenv("SHADOWS_GRAPH"):
                rows, n, e = self.graph.atlas()
                return dict(nodes=n, edges=e, matches=rows, device="Calculator index")
            if self.atlas is None:
                if not os.getenv("SHADOWS_GRAPH"):
                    raise ValueError("Select the SHADOWS graph snapshot first")
                self.atlas = Atlas(os.environ["SHADOWS_GRAPH"])
            a = self.atlas
            if op == "locate":
                return a.locate(arg.strip())
            if op == "member":
                return a.pick(*json.loads(arg))
            rows, n, e = self.graph.atlas()
            return dict(
                nodes=a.nodes + n,
                edges=a.edges + e,
                matches=a.rows + rows + self.library.atlas(),
                device=a.device,
            )
        if op in ("tree", "replay") or (op == "calculate" and self.is_tree(arg)):
            import re

            from lanes import number
            from nested import calculate_tree

            source, n, *ports = json.loads(arg) if op != "calculate" else (arg, 30)
            # Save concrete labels so an inverse lookup can restore the exact ports.
            x, y = ports or ["1/2", "3/4"]
            source = re.sub(
                r"\b([xy])\b(?!\s*\()",
                lambda m: f"{m[1]}({number(x if m[1] == 'x' else y)})",
                source,
            )
            result = calculate_tree(source, n)
            if op == "replay":
                return result
            with self.db:
                for row in result["rows"]:
                    self.graph.save_tree(row)
            return result
        if op == "sweep":
            from engine import sweep

            return sweep(arg)
        if op in ("lanes", "calculate", "invert"):
            from lanes import evaluate, invert, parse_call

            call = json.loads(arg) if op != "calculate" else parse_call(arg)
            if call:
                rows = invert(*call) if op == "invert" else evaluate(*call)
                with self.db:
                    for row in rows:
                        self.graph.add(row)
                    self.db.executemany(
                        "INSERT OR REPLACE INTO lanes VALUES(?,?,?,?,?,?,?,?,?)",
                        [
                            (
                                r["operator"],
                                r["lane"],
                                r["x"],
                                r["y"],
                                r["value"],
                                r["word"],
                                r["live"]["word"],
                                r["distance"],
                                json.dumps(r),
                            )
                            for r in rows
                        ],
                    )
                return dict(rows=rows, device=rows[0]["device"])
        if op == "calculate":
            r = calculate(arg)
            self.remember([r])
            return r
        if op == "solve":
            if (
                "≈" in arg
                or " (" in arg
                or arg.strip().startswith("cell:")
                or arg.strip().lower().endswith(("i", "j"))
            ):
                self.pending = {}
                return dict(self.search(arg.strip()), lookup=True)
            result = solve(arg)
            self.pending = {
                r["word"]: dict(r, device=result["device"]) for r in result["matches"]
            }
            return result
        if op == "accept":
            r = self.pending[arg]
            self.remember([r])
            return r
        if op == "receipt" and arg.startswith("math:"):
            return self.library.receipt(arg)
        if op == "receipt":
            return self.graph.receipt(arg)
        if op == "inspect":
            mode, _, word = arg.partition(":")
            if not word:
                word = mode
                mode = (
                    "expression"
                    if word.startswith("B") and len(word) > 1
                    else "operand"
                )
            r = record(g.parse(word, mode))
            if r["word"] != word:
                r["word"] = word
                r["cell"], r["rank"] = address(word)
            r["mode"] = mode
            r["device"] = verify([r])
            return r
        if op == "spatial":
            from mapping import spatial

            return spatial(os.environ.get("SHADOWS_GRAPH"), int(arg))
        if op == "graph" and arg.startswith("certificate:"):
            return self.library.certificate(arg)
        if op == "graph" and arg.startswith("math:"):
            return self.library.graph(arg)
        if op == "graph":
            path = os.environ.get("SHADOWS_GRAPH")
            local = self.graph.graph(arg)
            if self.library.db:
                from ontology import CATALOG

                symbol = next((k for k, v in CATALOG.items() if v == arg), None)
                if symbol:
                    local = local or dict(entity=arg, focus=None, matches=[])
                    local["instances"] = symbol
            if local and (arg.startswith("local:") or not path):
                return local
            if not path:
                raise ValueError(
                    "Set SHADOWS_GRAPH to the optional archive to expand these links"
                )
            from mapping import neighborhood

            result = neighborhood(path, arg)
            if self.library.db and arg.startswith("shadows:"):
                for rid, role in self.library.db.execute(
                    "select id,role from published where subject=?", (arg,)
                ):
                    item = self.library.search(f"math:{rid}")["matches"][0]
                    item["label"] = role + " · " + item["label"]
                    result["matches"].append(item)
            if local:
                result["matches"] += local["matches"]
                result["instances"] = local.get("instances")
                if local["focus"]:
                    result["focus"] = local["focus"]
                    result["projections"] = local["projections"]
            result["entity"] = arg
            result["focus"] = next(
                (o for o in MAP["outputs"] if o["node"] == arg), result.get("focus")
            )
            return result
        if op == "search":
            key = arg.strip()
            if key.startswith("readings:"):
                return self.library.search(key[9:])
            if key.startswith("page:"):
                offset, query = json.loads(key[5:])
                return self.library.search(query, offset)
            result = self.search(key)
            if (
                self.library.db
                and key
                and (
                    ":" not in key
                    or key.startswith(
                        ("live:", "cell:", "math:", "surface:", "recipe:")
                    )
                )
            ):
                if "#" in key and "," in key:
                    c, rank = key.split("#")
                    key = unrank([int(x) for x in c.strip("() ").split(",")], rank)
                page = self.library.search(key)
                if page["matches"]:
                    result["matches"].extend(page.pop("matches"))
                    result.update(page)
            for hit in result["matches"]:
                if hit.get("word") and "cell" not in hit:
                    hit["cell"], hit["rank"] = address(hit["word"])
            return result
        raise ValueError("Unknown request")

    def archive(self, key):
        """Page only exact arithmetic readings that the v3 calculator can load."""
        from engine import describe

        graph = os.environ.get("SHADOWS_GRAPH")
        if not graph:
            raise ValueError("Configure SHADOWS_GRAPH for the extended archive")
        database = Path(graph).resolve().parent / "Semantics/packets.sqlite3"
        if not database.is_file():
            raise ValueError("The optional packet index is unavailable")
        word = key.upper()
        if not key:
            raise ValueError("Enter a rational value or word")
        column, binding = ("w", word) if set(word) <= set("DTBR") else ("value", key)
        hits = []
        with closing(sqlite3.connect(database.as_uri() + "?mode=ro", uri=True)) as db:
            for w, mode, value in db.execute(
                f"SELECT w,mode,value FROM reading WHERE {column}=? AND status='exact' LIMIT 2000",
                (binding,),
            ):
                try:
                    expr, q = describe(g.parse(w, mode), [])
                except (ValueError, ZeroDivisionError):
                    continue
                if str(q) != value:
                    raise ValueError("Archive reading mismatch")
                hits.append(
                    dict(word=w, mode=mode, label=f"{expr} = {value}   ·   {mode}")
                )
                if len(hits) == 100:
                    break
        return dict(matches=hits)

    def archive_matches(self, key, hits):
        graph = os.getenv("SHADOWS_GRAPH")
        if not graph:
            return
        parent = Path(graph).resolve().parent
        cell = key.startswith("cell:")
        args = tuple(map(int, key[5:].split(","))) if cell else (key,)
        if cell and (len(args) != 4 or min(args) < 0):
            raise ValueError("Expected four DTBR counts")
        for file, sql in [
            (
                "Semantics/spatial.sqlite3",
                "select entity_id,projection from entity where projection=?",
            ),
            ("Closure/incidence.sqlite3", "select k,w from frame where w=?"),
        ]:
            path = parent / file
            if not path.is_file():
                continue
            if cell:
                sql = sql.split("where")[0] + "where d=? and t=? and b=? and r=?"
            with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
                for identifier, projection in db.execute(sql, args):
                    if isinstance(identifier, int):
                        hits.append(
                            dict(
                                incidence=identifier,
                                word=projection,
                                label=f"Whole graph · browse every {identifier}-port block",
                            )
                        )
                    else:
                        hits.append(
                            dict(
                                binding=True,
                                word=projection,
                                entity=identifier,
                                label="Spatial · " + identifier,
                            )
                        )

    def search(self, arg):
        if arg.startswith("generated:"):
            return dict(matches=self.graph.generated(arg[10:].strip()))
        if arg.startswith("archive:"):
            return self.archive(arg[8:].strip())
        if arg.startswith("live:"):
            word = arg[5:]
            rows = self.db.execute(
                "SELECT word,source,value FROM receipts WHERE json_extract(receipt,'$.live.word')=? LIMIT 100",
                (word,),
            )
            return dict(
                matches=[
                    dict(label=f"{s} = {v}   ·   Local execution", word=w)
                    for w, s, v in rows
                ]
            )
        if (
            "#" in arg
            and "," in arg.partition("#")[0]
            and arg.partition("#")[2].isdigit()
        ):
            c, k = arg.split("#")
            arg = unrank([int(x) for x in c.strip("() ").split(",")], k)
        key = arg.upper()
        projected = bool(key) and set(key) <= set("DTBR")
        hits = self.graph.find(key if projected else arg) if arg else []
        if arg.startswith("cell:"):
            self.archive_matches(arg, hits)
            hits.extend(
                dict(
                    label=r["node"] + " → " + r["target"],
                    word=r["word"],
                    entity=r["node"],
                    proof=r,
                )
                for r in MAP["outputs"]
                if ",".join(map(str, r["cell"])) == arg[5:]
            )
            return dict(matches=hits)
        if arg == "outputs:":
            hits.extend(
                dict(
                    label=r["node"] + " → " + r["target"],
                    word=r["word"],
                    entity=r["node"],
                    proof=r,
                )
                for r in MAP["outputs"]
            )
            return dict(matches=hits)
        bindings = hits
        hits = []
        from values import present

        for source, lane, w, v, display, raw in self.db.execute(
            "select source,lane,word,value,json_extract(receipt,'$.display'),json_extract(receipt,'$.raw') from trees where word=? or frame=? or value=? or source=? or ?=''",
            (key, key, arg, arg, arg),
        ):
            hits.append(
                dict(
                    nested=True,
                    source=source,
                    lane=lane,
                    word=key if projected else w,
                    label=f"{source} · {lane} → {display or present(v, raw=raw)}",
                )
            )
        for op, lane, x, y, value, w, dist, raw in self.db.execute(
            """SELECT op,lane,x,y,value,surface,distance,json_extract(receipt,'$.raw') FROM lanes
             WHERE value=? OR surface=? OR frame=? OR op=? OR ?='' ORDER BY distance""",
            (arg, key, key, arg, arg),
        ):
            hits.append(
                dict(
                    label=f"{op}  {lane}   ·   {x}, {y}   →   {present(value, op, json.loads(raw) if raw else None)}",
                    operator=op,
                    lane=lane,
                    x=x,
                    y=y,
                    word=key if projected else w,
                    distance=dist,
                )
            )
        for raw in STUDY:
            if arg == raw["value"] or key == raw["wire"]:
                hits.append(
                    dict(
                        label=raw["equation"] + "   ·   " + raw["polynomial"],
                        word=raw["wire"],
                        family=raw["polynomial"],
                    )
                )
        for w, s, v in self.db.execute(
            """SELECT word,source,value FROM receipts
                WHERE ?='' OR word=? OR value=? ORDER BY rowid DESC LIMIT 100""",
            (arg, key, arg),
        ):
            hits.append(dict(label=f"{s} = {v}   ·   Local", word=w))
        if arg:
            for o in MAP["operators"]:
                for lane in o["lanes"]:
                    if arg == o["operator"] or key in (
                        lane["surface"],
                        lane["frame"],
                        lane["wire"],
                    ):
                        hits.append(
                            dict(
                                label=o["operator"] + "   ·   " + lane["formula"],
                                operator=o["operator"],
                                lane=lane["lane"],
                                word=lane["frame"]
                                if key == lane["frame"]
                                else lane["surface"],
                                **(
                                    lane["frame_address"]
                                    if key == lane["frame"]
                                    else lane["address"]
                                ),
                            )
                        )
            for r in MAP["outputs"]:
                if key in (r["word"], r["output_wire"]) or (
                    len(arg) > 2 and arg.lower() in r["node"].lower()
                ):
                    hits.append(
                        dict(
                            label=r["node"] + "   →   " + r["target"],
                            entity=r["node"],
                            word=r["word"],
                            cell=r["cell"],
                            rank=r["rank"],
                            proof=r,
                        )
                    )
        if (
            arg
            and set(key) <= set("DTBR")
            and not any(h.get("word") == key for h in hits)
        ):
            try:
                expr, v = decode(key)
                hits.insert(0, dict(label=f"{expr} = {v}   ·   Decoded", word=key))
            except ValueError:
                pass
        if projected:
            self.archive_matches(key, bindings)
            return dict(matches=bindings + hits)
        return dict(matches=hits + bindings)


if __name__ == "__main__":
    session = Session(Path(sys.argv[1]))
    for line in sys.stdin:
        try:
            q = json.loads(line)
            result = session.handle(q["op"], q["arg"])
            print(json.dumps(result, allow_nan=False), flush=True)
        except Exception as exc:
            print(json.dumps(dict(error=str(exc) or type(exc).__name__)), flush=True)
