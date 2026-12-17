import json
import os
import tempfile
import unittest
from pathlib import Path

from codec import encode_addressed_wire
from constructions import call_trace, invert_trace
from engine import unrank
from grammar import parse
from worker import Session


class CallHistory(unittest.TestCase):
    def test_corrupt_history(self):
        tree = parse("RDDDDD")
        steps = call_trace(tree)
        self.assertEqual(invert_trace(encode_addressed_wire(steps)), tree)
        with self.assertRaises(ValueError):
            invert_trace(encode_addressed_wire((*steps, *steps)))


@unittest.skipUnless(
    os.getenv("SHADOWS_GRAPH")
    and (
        Path(os.getenv("SHADOWS_GRAPH", "")).parent / "Constructions.sqlite3"
    ).is_file(),
    "optional construction index",
)
class Archive(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.s = Session(Path(tmp.name))
        self.addCleanup(self.s.db.close)

    def test_readings(self):
        s = self.s
        start = s.graph.count()
        for kind in ("exact", "interval", "input", "guard"):
            r = s.handle("search", "readings:" + kind)
            self.assertEqual(sum(r["readingCounts"].values()), 2897968)
            first = r["matches"][0]
            info = s.handle("graph", first["entity"])
            receipt = s.handle("receipt", first["entity"])
            self.assertEqual(info["reading"], kind)
            self.assertEqual(
                receipt["live"]["word"],
                "".join(x[0] for x in receipt["live"]["events"]),
            )
            if kind == "interval":
                item = next(
                    x for x in info["matches"] if x["entity"].startswith("certificate:")
                )
                self.assertIn(
                    first["entity"],
                    [m["entity"] for m in s.handle("graph", item["entity"])["matches"]],
                )
        self.assertEqual(start, s.graph.count())

    def test_inverse_pages(self):
        first = self.s.handle("search", "readings:7/10")
        second = self.s.handle("search", 'page:[100,"7/10"]')
        self.assertTrue(first["mathMore"])
        self.assertFalse(
            set(r["entity"] for r in first["matches"])
            & set(r["entity"] for r in second["matches"])
        )
        item = second["matches"][0]
        data = self.s.handle("graph", item["entity"])
        for p in data["projections"]:
            self.assertEqual(unrank(p["cell"], p["rank"]), p["word"])
            hits = self.s.handle("search", p["word"])["matches"]
            self.assertIn(
                (item["entity"], p["role"]),
                [(r.get("entity"), r.get("role")) for r in hits],
            )
        root = self.s.handle("receipt", "math:1")
        self.assertEqual(root["live"]["events"], [])
        self.assertEqual(root["live"]["seeds"], [0, 2])

    def test_published(self):
        db = self.s.library.db
        for i, subject in db.execute(
            "select e.id,p.subject from extra e join published p on p.id=e.id"
        ):
            self.assertTrue(
                any(
                    x["entity"] == f"math:{i}"
                    for x in self.s.handle("graph", subject)["matches"]
                )
            )
            self.assertTrue(
                any(
                    x["entity"] == subject
                    for x in self.s.handle("graph", f"math:{i}")["matches"]
                )
            )
        self.assertEqual(
            db.execute(
                "select count(distinct subject) from published where role!='alternate'"
            ).fetchone()[0],
            2875,
        )

    def test_math_atlas(self):
        rows = self.s.library.atlas()
        self.assertEqual(sum(r["count"] for r in rows), 2897968)
        for i in [1, 13940, 2897968]:
            key = f"math:{i}"
            hit = self.s.handle("locate", key)
            self.assertEqual(
                self.s.handle("member", json.dumps([hit["arity"], hit["occurrence"]]))[
                    "entity"
                ],
                key,
            )
