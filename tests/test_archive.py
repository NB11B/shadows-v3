import os
import tempfile
import unittest
from pathlib import Path

from worker import Session


@unittest.skipUnless(os.environ.get("SHADOWS_GRAPH"), "optional external dataset")
class ExternalArchive(unittest.TestCase):
    def test_edges_and_readings(self):
        with tempfile.TemporaryDirectory() as d:
            s = Session(Path(d))
            n = "proof:proposition:2_1"
            self.assertEqual(len(s.handle("spatial", "0")["matches"]), 8357)
            first = s.handle("spatial", "0")["matches"][0]
            self.assertEqual(
                s.handle("graph", first["entity"])["matches"][0]["word"], "DBD"
            )
            edges = s.handle("graph", n)["matches"]
            self.assertIn("srcdecl:proposition:2_1", [e["entity"] for e in edges])
            a = s.search("archive:7/10")["matches"]
            self.assertGreaterEqual(len(a), 36)
            for x in a[:3]:
                r = s.handle("inspect", x["mode"] + ":" + x["word"])
                self.assertEqual(r["value"], "7/10")
            s.db.close()
