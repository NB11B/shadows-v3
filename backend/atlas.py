"""Full incidence projection with reversible addressing by arity and occurrence."""

import sqlite3
import subprocess
from pathlib import Path

import numpy as np
from engine import ROOT, unrank


class Atlas:
    def __init__(self, path):
        path = Path(path).resolve()
        self.db = sqlite3.connect(path.as_uri() + "?mode=ro", uri=True)
        ix = path.parent / "Closure/incidence.sqlite3"
        self.db.execute("attach ? as ix", (ix.as_uri() + "?mode=ro",))
        sql = self.db.execute
        self.nodes = sql("select count(*) from canonical_nodes").fetchone()[0]
        self.edges = sql("select count(*) from canonical_edges").fetchone()[0]
        n, lo, hi, total = sql(
            "select count(*),min(target),max(target),sum(arity) from ix.binding"
        ).fetchone()
        if (n, lo, hi, total) != (self.nodes, 1, self.nodes, self.edges) or sql(
            "select count(*) from ix.port"
        ).fetchone()[0] != self.edges:
            raise ValueError("Wrong incidence snapshot")
        degree = np.fromiter(
            (v for (v,) in sql("select arity from ix.binding order by target")),
            dtype=np.uint32,
            count=n,
        )
        # Compact rank/select directory. Each key retains its target and block.
        blocks = np.maximum(1, (degree + 15) // 16)
        target = np.repeat(np.arange(n, dtype=np.uint32), blocks)
        block = np.arange(len(target), dtype=np.uint32) - np.repeat(
            np.cumsum(blocks, dtype=np.uint32) - blocks, blocks
        )
        sizes = np.minimum(16, degree[target] - 16 * block)
        counts = np.bincount(sizes, minlength=17)
        self.device = "CPU incidence"
        exe = ROOT / "build/atlas"
        if exe.exists():
            run = subprocess.run(
                [exe],
                input=n.to_bytes(4, "little") + degree.tobytes(),
                capture_output=True,
                timeout=25,
            )
            if run.returncode == 0:
                if not np.array_equal(
                    np.frombuffer(run.stdout, dtype=np.uint32), counts
                ):
                    raise ValueError("GPU occupancy mismatch")
                self.device = "CUDA incidence"
            elif run.returncode != 2:
                raise ValueError("GPU projection failed")
        order = np.argsort(sizes, kind="stable")
        self.keys = np.stack([target[order] + 1, block[order]], axis=1)
        self.offset = np.cumsum(counts) - counts
        self.counts = counts
        self.rows = []
        for k, w, d, t, b, r, rank in [
            (0, "", 0, 0, 0, 0, "0"),
            *sql("select k,w,d,t,b,r,rank_decimal from ix.frame order by k"),
        ]:
            if k and unrank([d, t, b, r], rank) != w:
                raise ValueError("Invalid frame")
            count = int(counts[k])
            if count:
                self.rows.append(
                    dict(
                        arity=k,
                        word=w,
                        cell=[d, t, b, r],
                        rank=rank,
                        count=count,
                        group="Incidence" if k else "Root",
                        label=f"{k} ports   ·   {count:,} blocks   ·   {k * count:,} edges",
                    )
                )
        if sum(i["arity"] * i["count"] for i in self.rows) != self.edges:
            raise ValueError("Incomplete projection")

    def pick(self, k, i):
        if not 0 <= k <= 16 or not 0 <= i < self.counts[k]:
            raise ValueError("Outside frame class")
        target, block = map(int, self.keys[int(self.offset[k]) + i])
        node, label = self.db.execute(
            "select node_id,label from canonical_nodes where rowid=?", (target,)
        ).fetchone()
        links = []
        for j, source, kind, edge, origin, dest, actual in self.db.execute(
            """select p.ordinal,n.node_id,p.kind,e.edge_id,e.source_id,e.target_id,e.edge_type
          from ix.port p join canonical_nodes n on n.rowid=p.source join canonical_edges e on e.rowid=p.edge
          where p.target=? and p.ordinal between ? and ? order by p.ordinal""",
            (target, block * 16, block * 16 + 15),
        ):
            if (origin, dest, actual, j) != (
                source,
                node,
                kind,
                block * 16 + len(links),
            ):
                raise ValueError("Incidence mismatch")
            links.append(
                dict(entity=source, label=f"{j % 16} · {kind} · {source}", edge=edge)
            )
        if len(links) != k:
            raise ValueError("Missing edge")
        return dict(
            entity=node,
            label=label or node,
            links=links,
            block=block,
            occurrence=i,
            arity=k,
        )

    def locate(self, identifier):
        """Invert the stable target-major ordering, retaining the exact edge slot."""
        node = self.db.execute(
            "select rowid from canonical_nodes where node_id=?", (identifier,)
        ).fetchone()
        block = slot = 0
        if node:
            target = node[0]
        else:
            edge = self.db.execute(
                """select p.target,p.ordinal from canonical_edges e
                join ix.port p on p.edge=e.rowid where e.edge_id=?""",
                (identifier,),
            ).fetchone()
            if not edge:
                raise ValueError("Unknown graph node or edge ID")
            target, ordinal = edge
            block, slot = divmod(ordinal, 16)
        arity = self.db.execute(
            "select arity from ix.binding where target=?", (target,)
        ).fetchone()[0]
        k = min(16, arity - 16 * block)
        start = int(self.offset[k])
        pos = int(
            np.searchsorted(self.keys[start : start + int(self.counts[k]), 0], target)
        )
        if k == 16:
            pos += block
        r = self.pick(k, pos)
        if (
            r["block"] != block
            or (r["entity"] if node else r["links"][slot]["edge"]) != identifier
        ):
            raise ValueError("Reverse binding mismatch")
        return dict(r, slot=slot)
