"""Read only the selected neighborhood and its incidence frames."""

import json
import sqlite3
from contextlib import closing
from pathlib import Path

import codec
from engine import unrank


def neighborhood(path, node):
    path = Path(path).resolve()
    ix = path.parent / "Closure/incidence.sqlite3"
    archived = None
    edges = []
    focus = None
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        if node.startswith("shadows:"):
            row = db.execute(
                "SELECT primitive_projection,pascal_d,pascal_t,pascal_b,pascal_r,pascal_rank_dec FROM sh_wire_spatial_nodes WHERE entity_id=?",
                (node,),
            ).fetchone()
            if row:
                focus = dict(word=row[0], cell=list(row[1:5]), rank=str(row[5]))
            archive = path.parent / "Semantics/spatial.sqlite3"
            if archive.is_file():
                db.execute("attach ? as spatial", (archive.as_uri() + "?mode=ro",))
                native = db.execute(
                    "select raw,projection,seeds,d,t,b,r,rank0 from spatial.entity where entity_id=? and replay=1 and state_match=1",
                    (node,),
                ).fetchone()
                if native:
                    wire, w, seeds, *loc = native
                    steps = codec.decode_addressed_wire(wire)
                    if (
                        codec.encode_addressed_wire(steps) != wire
                        or "".join(s.op for s in steps) != w
                        or (unrank(loc[:4], loc[4]) if w else "") != w
                    ):
                        raise ValueError("Spatial inverse mismatch")
                    events = [
                        ["B", s.owner, list(s.endpoints)]
                        if s.op == "B"
                        else [s.op, s.target]
                        for s in steps
                    ]
                    archived = dict(
                        word=w,
                        events=events,
                        addressed=wire,
                        seeds=json.loads(seeds),
                        group="Spatial history",
                    )
            for a, b, sign in [
                ("parent_entity_id", "child_entity_id", "→"),
                ("child_entity_id", "parent_entity_id", "←"),
            ]:
                sql = f"""SELECT e.edge_rowid,e.op,e.edge_kind,s.entity_id,s.primitive_projection,
                     s.pascal_d,s.pascal_t,s.pascal_b,s.pascal_r,s.pascal_rank_dec,s.derived_equation
                     FROM sh_wire_prefix_edges e JOIN sh_wire_spatial_nodes s ON s.entity_id=e.{b}
                     WHERE e.{a}=? ORDER BY e.edge_rowid"""
                for (
                    key,
                    op,
                    kind,
                    target,
                    w,
                    d,
                    t,
                    bcount,
                    r,
                    rank,
                    label,
                ) in db.execute(sql, (node,)):
                    edges.append(
                        dict(
                            label=f"{sign} {op}   {kind}   {label or target}",
                            group=sign + " " + op,
                            entity=target,
                            word=w,
                            edge=f"prefix {key}",
                            cell=[d, t, bcount, r],
                            rank=str(rank),
                        )
                    )
        if ix.is_file():
            db.execute("attach ? as ix", (ix.as_uri() + "?mode=ro",))
            if focus is None:
                row = db.execute(
                    """SELECT f.w,f.d,f.t,f.b,f.r,f.rank_decimal,b.arity
                    FROM canonical_nodes n JOIN ix.binding b ON b.target=n.rowid
                    LEFT JOIN ix.frame f ON f.k=min(16,b.arity) WHERE n.node_id=?""",
                    (node,),
                ).fetchone()
                if row:
                    focus = dict(
                        word=row[0] or "",
                        cell=list(row[1:5]) if row[6] else [0] * 4,
                        rank=str(row[5] or 0),
                        arity=row[6],
                    )
        for a, b, sign in [
            ("source_id", "target_id", "→"),
            ("target_id", "source_id", "←"),
        ]:
            query = f"SELECT rowid,edge_id,edge_type,{b} FROM canonical_edges WHERE {a}=? ORDER BY rowid"
            for key, edge, kind, target in db.execute(query, (node,)):
                item = dict(
                    label=f"{sign} {kind}   {target}",
                    entity=target,
                    edge=edge,
                    group=sign + " " + kind,
                )
                if ix.is_file():
                    row = db.execute(
                        """SELECT f.w,p.ordinal/16,p.ordinal%16,f.d,f.t,f.b,f.r,f.rank_decimal FROM ix.port p
                    JOIN ix.binding b ON b.target=p.target
                    JOIN ix.frame f ON f.k=min(16,b.arity-16*(p.ordinal/16))
                    JOIN canonical_nodes s ON s.rowid=p.source
                    JOIN canonical_nodes t ON t.rowid=p.target
                    WHERE p.edge=? AND s.node_id=? AND t.node_id=? AND p.kind=?""",
                        (
                            key,
                            *((node, target) if sign == "→" else (target, node)),
                            kind,
                        ),
                    ).fetchone()
                    if row:
                        item.update(
                            word=row[0],
                            block=row[1],
                            slot=row[2],
                            cell=list(row[3:7]),
                            rank=str(row[7]),
                        )
                edges.append(item)
    return dict(matches=edges, focus=focus, history=archived)


def spatial(graph, offset):
    if not graph:
        raise ValueError("The spatial index needs SHADOWS_GRAPH")
    path = Path(graph).resolve().parent / "Semantics/spatial.sqlite3"
    with closing(sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)) as db:
        count = db.execute("select count(*) from entity").fetchone()[0]
        if not 0 <= offset < count:
            raise ValueError("Invalid spatial offset")
        sql = """select entity_id,corpus,projection,d,t,b,r,rank0 from entity order by entity_id"""
        rows = [
            dict(
                entity=n,
                group=c.split("_")[0],
                label=n,
                word=w,
                cell=[d, t, b, r],
                rank=str(k),
            )
            for n, c, w, d, t, b, r, k in db.execute(sql)
        ]
        return dict(matches=rows, total=count, offset=offset)
