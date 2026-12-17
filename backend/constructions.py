"""Read-only construction bindings. IDs refer to immutable packet rowids."""

import sqlite3
from array import array
from fractions import Fraction
from pathlib import Path
from weakref import finalize

import codec
import grammar as g
import history
from engine import address, unrank
from history import check
from lanes import bound


def location(w):
    return address(w) if w else ([0, 0, 0, 0], "0")


def expression(t):
    if isinstance(t, g.Packet):
        a, b = t.count_pair()
        return f"({a}/{b})" if t.denominator else str(a)
    args = [expression(c) for c in t.args]
    if t.tag in g.ARITHMETIC:
        return f"({args[0]} {t.name} {args[1]})"
    if t.name in ("x", "y"):
        return t.name
    return bound(t.name, *(args + ["", ""])[:2])


def program(t):
    if isinstance(t, g.Packet):
        return b"P" + (t.numerator + (t.denominator or "")).encode() + b";"
    return bytes([len(t.args)]) + t.tag.encode() + b";" + b"".join(map(program, t.args))


def inverse(code):
    it = iter(code.split(b";"))

    def read():
        token = next(it)
        if token[0] == 80:
            a, b = token[1:].decode().split("B", 1)
            return g.Packet(a + "B", b or None)
        tag = token[1:].decode()
        check(g.ARITY[g.TAGS[tag]] == token[0], "Wrong instruction arity")
        return g.Call(tag, tuple(read() for _ in range(token[0])))

    t = read()
    check(list(it) == [b""], "Trailing instruction")
    return t


def call_trace(tree):
    # Packet leaves retain the unreduced spelling. All operand sites are local
    # to this tree, with a continuation exit on each fan.
    steps = []
    cursor = 1

    def walk(t, p):
        nonlocal cursor
        packet = isinstance(t, g.Packet)
        args = () if packet else t.args
        tag = "packet:" + t.wire() if packet else t.tag
        n = 3 if len(args) == 2 else 2
        exits = tuple(range(cursor, cursor + n))
        cursor += n
        steps.append(
            codec.AddressedStep(
                "T" if n == 3 else "D",
                target=p,
                operand_bindings=(("tag", tag), ("arity", str(len(args)))),
            )
        )
        for i, c in enumerate(args):
            walk(c, exits[i])
        steps.append(codec.AddressedStep("B", owner=p, endpoints=exits))
        steps.append(codec.AddressedStep("R", target=p))

    walk(tree, 0)
    return tuple(steps)


def invert_trace(wire):
    steps = codec.decode_addressed_wire(wire)
    it = iter(steps)

    def read():
        tag, n = [v for k, v in next(it).operand_bindings]
        args = tuple(read() for _ in range(int(n)))
        next(it)
        next(it)
        return (
            g.parse(tag[7:], "operand")
            if tag.startswith("packet:")
            else g.Call(tag, args)
        )

    tree = read()
    check(call_trace(tree) == steps, "Call frame binding mismatch")
    return tree


def verify_row(row):
    (
        rid,
        w,
        mode,
        code,
        recipe,
        n,
        q,
        value,
        rd,
        rt,
        rb,
        rk,
        status,
        raw,
        live,
        d,
        t,
        b,
        rank,
        proof,
        category,
    ) = row
    tree = inverse(code)
    check(
        program(tree) == code
        and tree == g.parse(w, mode)
        and (g.operand_wire(tree) if mode == "operand" else tree.wire()) == w,
        "Source program mismatch",
    )
    source = expression(tree)
    wire = None
    if status == "exact":
        check(
            history.compile_term(tree) == recipe and history.lower(recipe) == raw,
            "Lowering mismatch",
        )
        a, v, word, seeds, events = history.decode(raw, True)
        check(
            (a, v, word) == (n, q, live)
            and history.readback(recipe) == (a, v)
            and str(Fraction(a, v)) == value,
            "Signed value mismatch",
        )
        fields = [len(seeds), *seeds]
        for op, site, *ep in events:
            fields.extend((ord(op), site))
            if ep:
                fields.extend([len(ep[0]), *ep[0]])
        check(array("H", fields).tobytes() == raw, "Incomplete primitive stream")
        rw = recipe.translate(None, b"UE").decode()
        check(location(rw) == ([rd, rt, rb, 0], rk), "Recipe address mismatch")
        cell = [d, t, b, 0]
        kind = "exact"
    else:
        check(raw is None and proof is not None, "Unbound source")
        steps = call_trace(tree)
        wire = codec.encode_addressed_wire(steps)
        check(invert_trace(wire) == tree, "Call inverse mismatch")
        live = "".join(s.op for s in steps)
        cell, rank = location(live)
        kind = {
            "bounded": "interval",
            "certified": "interval",
            "DomainError": "guard",
            "Unresolved": "guard",
            "input": "input",
        }[category]
    check(
        (unrank(cell, rank) if sum(cell) else "") == live and (live or rank == "0"),
        "Execution rank mismatch",
    )
    return (rid, kind, source, w, mode, value, live, *cell, rank, proof, wire)


def projection(w, label):
    c, k = location(w)
    return dict(word=w, cell=c, rank=k, group=label)


def interval(blob):
    import json
    import zlib

    def rational(v):
        n, d = v["Q"]
        q = Fraction(int(n, 16), int(d, 16))
        if max(q.numerator.bit_length(), q.denominator.bit_length()) > 13000:
            return f"{hex(q.numerator)}/{hex(q.denominator)}"
        return str(q)

    def component(v):
        a, b = map(rational, v["fields"])
        return a if a == b else f"[{a}, {b}]"

    real, imag = map(component, json.loads(zlib.decompress(blob))["fields"][:2])
    return real if imag == "0" else f"{real} + {imag}i"


class Library:
    page_size = 100

    def __init__(self, graph):
        self.db = None
        self.counts = {}
        if not graph:
            return
        graph = Path(graph).resolve()
        path = graph.parent / "Constructions.sqlite3"
        if not path.is_file() or not all(
            (graph.parent / "Semantics" / f"{n}.sqlite3").is_file()
            for n in ("packets", "live", "derivations", "analytic")
        ):
            return
        db = sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)
        try:
            for alias, file in [
                ("pk", "packets"),
                ("h", "live"),
                ("a", "analytic"),
                ("dag", "derivations"),
            ]:
                db.execute(
                    f"attach ? as {alias}",
                    (
                        (graph.parent / "Semantics" / f"{file}.sqlite3").as_uri()
                        + "?mode=ro",
                    ),
                )
            db.execute("attach ? as snapshot", (graph.as_uri() + "?mode=ro",))
            self.counts = dict(db.execute("select kind,n from totals"))
            self.db = db
            finalize(self, db.close)
        except Exception:
            db.close()
            raise

    def search(self, key, offset=0):
        check(self.db is not None, "Construction index unavailable")
        check(0 <= offset <= 3 * sum(self.counts.values()), "Invalid page")
        args = ()
        table = "construction"
        cols = "id,kind,source,mode,value,word,'execution'"
        order = "id"
        if not key:
            where = "1"
        elif key in self.counts:
            where = "kind=?"
            args = (key,)
        elif key.startswith("math:") and key[5:].isdigit():
            where = "id=?"
            args = (int(key[5:]),)
        elif key.startswith("operator:"):
            where = "id in (select id from projection where op=?)"
            args = (key[9:],)
        elif key.startswith("live:"):
            where = "word=?"
            args = (key[5:].upper(),)
        elif key.startswith(("cell:", "recipe:", "surface:")) or set(
            key.upper()
        ) <= set("DTBR"):
            table = "addresses p join construction c on c.id=p.id"
            order = "p.id,p.role"
            cols = "c.id,c.kind,c.source,c.mode,c.value,p.word,p.role"
            if key.startswith("cell:"):
                args = tuple(map(int, key[5:].split(",")))
                check(len(args) == 4 and min(args) >= 0, "Expected D,T,B,R")
                where = "p.d=? and p.t=? and p.b=? and p.r=?"
            elif ":" in key:
                role, word = key.split(":", 1)
                args = (role, word.upper())
                where = "p.role=? and p.word=?"
            else:
                where = "p.word=?"
                args = (key.upper(),)
        else:
            where = "value=? or source=?"
            args = (key, key)
        sql = f"select {cols} from {table} where {where} order by {order} limit ? offset ?"
        rows = self.db.execute(sql, (*args, self.page_size + 1, offset)).fetchall()
        matches = []
        for i, kind, src, mode, v, word, role in rows[: self.page_size]:
            matches.append(
                dict(
                    entity=f"math:{i}",
                    binding=True,
                    mode=mode,
                    role=role,
                    label=f"{src} → {v or kind} · {mode} · {role} · #{i}",
                    **projection(word, kind),
                )
            )
        return dict(
            matches=matches,
            mathKey=key,
            mathOffset=offset,
            mathMore=len(rows) > self.page_size,
            mathSize=len(matches),
        )

    def receipt(self, ident):
        check(self.db is not None, "Archive not installed")
        i = int(ident.split(":")[1])
        row = self.db.execute(
            """select c.kind,c.source,c.surface,c.mode,c.value,c.word,c.proof,c.wire,
        coalesce(p.program,e.program),coalesce(p.recipe,e.recipe),coalesce(h.stream,e.stream),
        case when e.id is null then p.w else c.surface end,case when e.id is null then p.mode else c.mode end from construction c
        left join pk.reading p on p.rowid=c.id left join h.history h on h.id=c.id left join extra e on e.id=c.id where c.id=?""",
            (i,),
        ).fetchone()
        if not row:
            raise ValueError("Unknown construction")
        kind, src, w, mode, v, word, proof, wire, code, recipe, stream, pw, pm = row
        tree = inverse(code)
        check(
            (pw, pm) == (w, mode)
            and tree == g.parse(w, mode)
            and expression(tree) == src,
            "Snapshot mismatch",
        )
        if kind == "exact":
            n, q, actual, seeds, events = history.decode(stream, True)
            check(
                actual == word
                and history.compile_term(tree) == recipe
                and history.lower(recipe) == stream
                and str(Fraction(n, q)) == v,
                "Saved execution mismatch",
            )
            live = dict(
                **projection(word, "Signed execution"),
                events=events,
                seeds=seeds,
                ports=[n, q],
                recipe=recipe.decode(),
            )
        else:
            check(invert_trace(wire) == tree, "Call trace mismatch")
            events = [
                ["B", s.owner, list(s.endpoints)] if s.op == "B" else [s.op, s.target]
                for s in codec.decode_addressed_wire(wire)
            ]
            check("".join(e[0] for e in events) == word, "Frame projection mismatch")
            live = dict(
                **projection(word, "Call history"),
                events=events,
                seeds=[0],
                addressed=wire,
            )
            if kind == "guard":
                v = (
                    "Undefined · "
                    + self.db.execute(
                        "select reason from dag.domain where id=?", (proof,)
                    ).fetchone()[0]
                )
            elif kind == "input":
                v = "Open input · " + ", ".join(
                    r[0]
                    for r in self.db.execute(
                        "select port from dag.free_input where id=?", (proof,)
                    )
                )
            elif proof < 0:
                import json

                box = json.loads(
                    self.db.execute(
                        "select result from extra where id=?", (i,)
                    ).fetchone()[0]
                )
                v = (
                    "Enclosure · ["
                    + ", ".join(box["real"])
                    + "] + ["
                    + ", ".join(box["imag"])
                    + "]i"
                )
            else:
                root, blob = self.db.execute(
                    "select s.id,s.result from dag.root r join dag.step s on r.step=s.id join a.proof p on p.id=r.id where r.id=? and s.result=p.result",
                    (proof,),
                ).fetchone()
                live["certificateRoot"] = root
                v = "Enclosure · " + interval(blob)
        nodes = []
        links = []

        def walk(t, depth):
            children = [walk(a, depth + 1) for a in getattr(t, "args", ())]
            j = len(nodes)
            title = expression(t)
            nodeword = t.wire() if depth else w
            try:
                out = str(Fraction(*history.readback(history.compile_term(t))))
            except (LookupError, ZeroDivisionError):
                out = "symbolic"
            if depth == 0:
                out = v
            nodes.append(
                dict(
                    name=t.name if isinstance(t, g.Call) else title,
                    source=title,
                    word=nodeword,
                    value=out,
                    display=out,
                    depth=depth,
                    children=children,
                )
            )
            links.append(
                dict(
                    entity=f"math:{i}:{j}",
                    occurrence=j,
                    label=f"#{j + 1}  {title} → {out}",
                    value=out,
                    **projection(nodeword, "Operand" if depth else "Surface"),
                )
            )
            return j

        walk(tree, 0)
        return dict(
            outputId=f"math:{i}",
            source=src,
            word=w,
            mode=mode,
            cell=address(w)[0],
            rank=address(w)[1],
            nodes=nodes,
            ontology=links,
            value=v,
            display=v,
            live=live,
            kind=kind,
            device="Archive · " + live["group"],
            recovered=f"Construction #{i} · {mode} · {kind}",
        )

    def certificate(self, ident):
        idx = int(ident.split(":")[1])

        def step(i):
            record = self.db.execute(
                "select op,result,projection,wire from dag.step join dag.local using(arity) where id=?",
                (i,),
            ).fetchone()
            if not record:
                raise ValueError("Missing derivation step")
            op, blob, w, wire = record
            return dict(
                entity=f"certificate:{i}",
                label=f"{op} · {interval(blob)}",
                binding=True,
                wire=wire,
                **projection(w, "Interval certificate"),
            )

        focus = step(idx)
        links = []
        for source, target, arrow in [
            ("parent", "child", "← input"),
            ("child", "parent", "→ used by"),
        ]:
            for other, pos in self.db.execute(
                f"select {target},position from dag.argument where {source}=? order by position",
                (idx,),
            ):
                item = step(other)
                item["label"] = f"{arrow} {pos + 1} · " + item["label"]
                links.append(item)
        for rid, source, w in self.db.execute(
            "select c.id,c.source,c.word from dag.root r join construction c on c.proof=r.id where r.step=?",
            (idx,),
        ):
            links.append(
                dict(
                    entity=f"math:{rid}",
                    label="→ encloses " + source,
                    binding=True,
                    **projection(w, "Reading"),
                )
            )
        return dict(entity=ident, focus=focus, matches=links)

    def graph(self, ident):
        row = self.receipt(ident)
        root = row["outputId"]
        i = int(ident.split(":")[2]) if ident.count(":") == 2 else len(row["nodes"]) - 1
        check(0 <= i < len(row["nodes"]), "Unknown operand")
        node = row["nodes"][i]
        focus = dict(row["ontology"][i], retained=True)
        projections = [projection(node["word"], "Surface")]
        links = []
        from ontology import CATALOG

        name = node["name"]
        if name in CATALOG:
            links.append(
                dict(
                    entity=CATALOG[name],
                    label="← operator · " + name,
                    binding=True,
                    group="Operator",
                )
            )
        for port, j in enumerate(node["children"], 1):
            child = row["ontology"][j]
            links.append(
                dict(child, binding=True, label=f"← input {port} · " + child["label"])
            )
        for j, p in enumerate(row["nodes"]):
            if i in p["children"]:
                links.append(
                    dict(
                        row["ontology"][j], binding=True, label="→ feeds " + p["source"]
                    )
                )
        if i == len(row["nodes"]) - 1:
            live = row["live"]
            projections.insert(0, projection(live["word"], live["group"]))
            if "certificateRoot" in live:
                step = live["certificateRoot"]
                links.append(
                    dict(
                        entity=f"certificate:{step}",
                        label=f"← interval derivation #{step}",
                        binding=True,
                        group="Certificate",
                    )
                )
            if "recipe" in live:
                projections.append(
                    projection(
                        live["recipe"].replace("E", "").replace("U", ""),
                        "Signed recipe",
                    )
                )
            for subject, expr, role in self.db.execute(
                "select subject,label,role from published where id=?",
                (int(root.split(":")[1]),),
            ):
                links.append(
                    dict(
                        entity=subject,
                        label=f"Published · {role} · {expr}",
                        group="Published",
                        binding=True,
                        word=row["word"],
                    )
                )
        for item in projections:
            item["role"] = {"Surface": "surface", "Signed recipe": "recipe"}.get(
                item["group"], "execution"
            )
        return dict(
            entity=ident,
            focus=focus,
            projections=projections,
            matches=links,
            reading=row["kind"],
            readingId=root,
        )

    def atlas(self):
        if not self.db:
            return []
        if not hasattr(self, "cells"):
            self.cells = []
            for (
                d,
                t,
                b,
                r,
                count,
                w,
                rank,
            ) in self.db.execute("""select c.d,c.t,c.b,c.r,g.n,c.word,c.rank from
                (select min(id) id,count(*) n from construction group by d,t,b,r) g join construction c on c.id=g.id"""):
                cell = [d, t, b, r]
                key = "mathcell:" + ",".join(map(str, cell))
                self.cells.append(
                    dict(
                        arity=key,
                        word=w,
                        cell=cell,
                        rank=rank,
                        count=count,
                        group="Math readings",
                        label=f"{count:,} readings · DTBR {d},{t},{b},{r}",
                    )
                )
            check(
                sum(c["count"] for c in self.cells) == sum(self.counts.values()),
                "Missing archive occurrences",
            )
        return self.cells

    def pick(self, key, index):
        cell = tuple(map(int, key.split(":", 1)[1].split(",")))
        check(len(cell) == 4 and index >= 0, "Invalid occurrence")
        result = self.db.execute(
            "select id,source,word,rank,kind from construction where d=? and t=? and b=? and r=? order by rank,id limit 1 offset ?",
            (*cell, index),
        ).fetchone()
        check(result is not None, "No such reading")
        rid, src, w, rank, kind = result
        ident = f"math:{rid}"
        return dict(
            entity=ident,
            word=w,
            cell=list(cell),
            rank=rank,
            arity=key,
            occurrence=index,
            block=0,
            label=src,
            group=kind,
            links=self.graph(ident)["matches"],
        )

    def locate(self, ident):
        rid = int(ident[5:])
        row = self.db.execute(
            "select d,t,b,r,rank from construction where id=?", (rid,)
        ).fetchone()
        check(row is not None, "No such reading")
        *cell, rank = row
        index = self.db.execute(
            "select count(*) from construction where d=? and t=? and b=? and r=? and (rank,id)<(?,?)",
            (*cell, rank, rid),
        ).fetchone()[0]
        result = self.pick("mathcell:" + ",".join(map(str, cell)), index)
        check(result["entity"] == ident, "Reading occurrence mismatch")
        return result
