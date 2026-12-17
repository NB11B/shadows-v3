import os
import tempfile
import unittest
from pathlib import Path

from engine import MAP, unrank
from worker import Session


class Ontology(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.session = Session(Path(tmp.name))
        self.addCleanup(self.session.db.close)

    def test_follow(self):
        source = "exp(i()*pi())"
        rows = self.session.handle("calculate", source)["rows"]
        for r in rows:
            links = r["ontology"]
            self.assertEqual([v["parent"] for v in links], [2, 2, 3, None])
            self.assertEqual([v["port"] for v in links], [1, 2, 1, None])
            self.assertEqual(links[-1]["word"], r["live"]["word"])
            self.assertEqual(len({v["entity"] for v in links}), 4)
            for v in links:
                self.assertEqual(unrank(v["cell"], v["rank"]), v["word"])
            self.assertEqual(links[0]["word"], r["segments"][0]["frame"])
        found = self.session.handle("solve", rows[0]["value"])
        self.assertTrue(found["lookup"])
        self.assertEqual(found["matches"][0]["source"], source)

    def test_repeated_operands_and_literals(self):
        r = self.session.handle("calculate", "1+2*2")
        links = r["ontology"]
        self.assertEqual([v["parent"] for v in links], [4, 3, 3, 4, None])
        self.assertEqual(links[-1]["word"], r["word"])
        for row in self.session.handle("calculate", "sin(sqr(2))")["rows"]:
            self.assertNotIn("word", row["ontology"][0])
            self.assertEqual(row["ontology"][1]["word"], row["segments"][0]["frame"])

    @unittest.skipUnless(os.getenv("SHADOWS_GRAPH"), "optional archive")
    def test_archive(self):
        for output in MAP["outputs"]:
            with self.subTest(node=output["node"]):
                item = self.session.handle("graph", output["node"])
                self.assertEqual(item["focus"], output)
                self.assertEqual(unrank(output["cell"], output["rank"]), output["word"])
                (edge,) = [e for e in item["matches"] if e["edge"] == output["edge"]]
                self.assertEqual(edge["entity"], output["target"])
                for field in ("word", "block", "slot", "rank", "cell"):
                    self.assertEqual(edge[field], output[field])
