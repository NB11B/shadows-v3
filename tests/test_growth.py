import os
import tempfile
import unittest
from pathlib import Path

from engine import MAP
from worker import Session


class Growth(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name)
        self.s = Session(self.path)
        self.addCleanup(lambda: self.s.db.close())

    def test_replay(self):
        run = self.s.handle
        r = run("calculate", "exp(i()*pi())")
        self.assertEqual(r["outputs"], len(MAP["outputs"]) + 4)
        row = r["rows"][0]
        self.assertIn("π ≈ ", row["nodes"][1]["display"])
        node = row["ontology"][1]
        target = node["entity"]
        self.assertTrue(
            any(x["entity"] == target for x in run("graph", node["catalog"])["matches"])
        )
        self.assertEqual(run("calculate", row["source"])["outputs"], r["outputs"])
        self.s.db.close()
        self.s = Session(self.path)
        key = ",".join(map(str, node["cell"])) + "#" + node["rank"]
        hits = self.s.handle("search", key)["matches"]
        self.assertTrue(any(x.get("entity") == target for x in hits))
        self.assertEqual(
            len(self.s.handle("search", "outputs:")["matches"]), r["outputs"]
        )
        self.assertEqual(self.s.handle("graph", target)["focus"]["word"], node["word"])

    def test_exact(self):
        r = self.s.handle("calculate", "1/2+1/4")
        self.assertEqual(r["display"], "3/4 (0.75)")
        self.assertEqual(r["outputs"], 598)
        self.assertTrue(
            any(h.get("binding") for h in self.s.search(r["live"]["word"])["matches"])
        )

    @unittest.skipUnless(os.getenv("SHADOWS_GRAPH"), "external graph")
    def test_whole(self):
        r = self.s.handle("calculate", "pi()")["rows"][0]
        graph = self.s.handle("atlas", "")
        self.addCleanup(self.s.atlas.db.close)
        self.assertGreater(graph["nodes"], 4226230)
        self.assertGreater(graph["edges"], 4561662)
        hit = self.s.handle("locate", r["outputId"])
        self.assertEqual(hit["word"], r["live"]["word"])
        self.assertTrue(self.s.search(r["raw"][0])["matches"])

    def test_constants_and_cells(self):
        for expr, symbol in [("pi()", "π"), ("e()", "e")]:
            r = self.s.handle("calculate", expr)["rows"][0]
            self.assertTrue(
                r["display"].startswith(symbol + " ≈ " + r["raw"][0] + " (")
            )
            self.assertTrue(r["display"].endswith(")"))
            import math
            from fractions import Fraction

            self.assertLess(
                abs(
                    float(Fraction(r["raw"][0]))
                    - (math.pi if symbol == "π" else math.e)
                ),
                1e-12,
            )
            self.assertTrue(
                any(
                    x.get("entity") == r["outputId"]
                    for x in self.s.search("cell:1,0,1,1")["matches"]
                )
            )

    @unittest.skipUnless(os.getenv("SHADOWS_GRAPH"), "external graph")
    def test_archive_crosswalk(self):
        r = self.s.handle("calculate", "exp(1)")["rows"][0]
        op = r["ontology"][0]["catalog"]
        links = self.s.handle("graph", op)["matches"]
        target = next(v["entity"] for v in links if v.get("edge") == "Scoped reference")
        self.assertTrue(
            any(v["entity"] == op for v in self.s.handle("graph", target)["matches"])
        )
        self.assertEqual(len(self.s.graph.catalog), 36)
