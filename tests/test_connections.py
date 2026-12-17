import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from engine import unrank
from worker import Session


class Connections(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.path = Path(folder.name)
        self.s = Session(self.path)
        self.addCleanup(lambda: self.s.db.close())

    def test_cells_keep_matching_word_and_rank(self):
        for expr in ("pi()", "1/5+(1/2*1)"):
            data = self.s.handle("calculate", expr)
            r = data.get("rows", [data])[0]
            for word in (r["word"], r["live"]["word"]):
                cell = [word.count(x) for x in "DTBR"]
                hits = self.s.search("cell:" + ",".join(map(str, cell)))["matches"]
                match = next(
                    x
                    for x in hits
                    if x.get("entity") == r["outputId"] and x.get("word") == word
                )
                self.assertEqual(unrank(match["cell"], match["rank"]), word)
                self.assertEqual(
                    self.s.handle("graph", r["outputId"])["focus"]["addresses"].count(
                        word
                    ),
                    1,
                )

    def test_catalog_and_proofs_are_mappable(self):
        for key, count in [("sin", 4), ("proof:", 597)]:
            hits = self.s.search(key)["matches"]
            self.assertEqual(len(hits), count)
            for hit in hits:
                self.assertEqual(unrank(hit["cell"], hit["rank"]), hit["word"])

    def test_replay_is_read_only_until_commit(self):
        payload = '["sin(sqr(1/2))",30]'
        before = self.s.db.total_changes
        preview = self.s.handle("replay", payload)["rows"]
        self.assertEqual(self.s.db.total_changes, before)
        saved = self.s.handle("tree", payload)["rows"]
        self.assertEqual(len(saved), 4)
        for a, b in zip(preview, saved):
            self.assertEqual(a["word"], self.s.handle("receipt", b["outputId"])["word"])

    def test_audit_releases_live_profile_before_replay(self):
        import audit_generation

        r = self.s.handle("calculate", "sin(sqr(1/2))")["rows"][0]
        with self.s.db:
            self.s.db.execute(
                "insert into kg_generated values(?,?,?,?,?,?,?)",
                (r["outputId"], "pair", "sin", 2, "[30]", "[4]", 0),
            )
        self.s.db.execute("pragma busy_timeout=50")
        original = audit_generation.recover_tree

        def concurrent_replay(row):
            with self.s.db:
                self.s.db.execute("create table concurrent_write(id)")
            return original(row)

        with patch.object(audit_generation, "recover_tree", concurrent_replay):
            self.assertEqual(
                audit_generation.audit(self.path / "receipts.db")["outputs"], 1
            )

    def test_immutable_output(self):
        r = self.s.handle("calculate", "sin(sqr(0.5))")["rows"][0]
        old = r["outputId"]
        with self.s.db:
            self.s.db.execute(
                "insert into kg_generated values(?,?,?,?,?,?,?)",
                (old, "pair", "sin", 2, "[30]", "[4]", 0),
            )
            self.s.db.execute("delete from trees where lane=?", (r["lane"],))
        self.s.db.close()
        self.s = Session(self.path)
        self.assertEqual(
            self.s.handle("graph", old)["generation"]["source"], r["source"]
        )
        self.assertEqual(self.s.handle("receipt", old)["word"], r["word"])

    @unittest.skipUnless(os.getenv("SHADOWS_GRAPH"), "snapshot")
    def test_reconnect_catalog(self):
        self.s.db.close()
        with patch.dict(os.environ, SHADOWS_GRAPH=""):
            self.s = Session(self.path)
            ident = self.s.handle("calculate", "pi()")["rows"][0]["ontology"][0][
                "catalog"
            ]
            self.s.db.close()
        self.s = Session(self.path)
        word = self.s.graph.catalog[ident]
        key = "cell:" + ",".join(str(word.count(k)) for k in "DTBR")
        self.assertTrue(
            any(x.get("entity") == ident for x in self.s.search(key)["matches"])
        )
