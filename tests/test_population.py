import json
import tempfile
import unittest
from pathlib import Path

from nested import parse
from populate import OPS, candidates, check, deep, generate
from worker import Session


class Population(unittest.TestCase):
    def test_coverage(self):
        cases = list(candidates())
        self.assertEqual(len(cases), 36 + 36 * 38)
        self.assertEqual(len(set(cases)), len(cases))
        for op in OPS:
            expr = deep(op, 6)
            self.assertEqual(sum(name != "literal" for name, _, _ in parse(expr)), 6)

    def test_fail_closed(self):
        data = generate(("sin(0.5)", (30, 60, 90)))
        self.assertEqual(len(data["rows"]), 4)
        self.assertTrue(data["classes"]["stable"])
        r = data["rows"][0]
        check(r, parse(data["source"]))
        r["live"]["events"][0][0] = "invalid"
        with self.assertRaises(ValueError):
            check(r, parse(data["source"]))

    def test_numerical_replays(self):
        for source in (
            "ln(i())",
            "tan(pi())",
            "avg(cos(0.5), 0.75)",
            "arcsin(tan(0.5))",
            "arccos(tan(0.5))",
            "avg(0.5, arccos(0.5))",
        ):
            with self.subTest(source=source):
                self.assertEqual(len(generate((source, [30]))["rows"]), 4)

    def test_complex_domain(self):
        from populate import alternate, attempt

        self.assertEqual(attempt(("arcsin(pi())", [30]))[1], "ready")
        self.assertIsNone(alternate("arcsin(pi())"))
        self.assertIsNotNone(alternate("arcosh(x(0.5))"))

    def test_all_previously_missing_pairs(self):
        cases = json.loads(Path(__file__).with_name("continuations.json").read_text())
        self.assertEqual(len(set(cases)), 62)
        singular = {
            "artanh(one())",
            "artanh(neg1())",
            "log(one(), 0.75)",
            "arctan(i())",
        }
        for source in cases:
            with self.subTest(source=source):
                rows = generate((source, [30, 60, 90]))["rows"]
                self.assertEqual([row["index"] for row in rows], list(range(4)))
                for row in rows:
                    self.assertEqual(row.get("raw") is None, source in singular)
                    self.assertEqual("domainError" in row, source in singular)
                    self.assertIn("continuation", row["segments"][-1])
                    if source in singular:
                        self.assertEqual(row["segments"][-1]["continuation"], "pole")

    def test_domain_history(self):
        with tempfile.TemporaryDirectory() as folder:
            s = Session(Path(folder))
            try:
                for source in ["arctan(i())", "artanh(neg1())", "log(one(),0.75)"]:
                    for row in s.handle("calculate", source)["rows"]:
                        self.assertTrue(row["display"].startswith("Undefined"))
                        self.assertIsNone(row["raw"])
                        self.assertEqual(
                            s.handle("receipt", row["outputId"])["display"],
                            row["display"],
                        )
                        self.assertTrue(
                            any(
                                h.get("entity") == row["outputId"]
                                for h in s.search(row["word"])["matches"]
                            )
                        )
                        self.assertFalse(
                            s.db.execute(
                                "select 1 from kg_key where key='0' and id=?",
                                (row["outputId"],),
                            ).fetchone()
                        )
                with self.assertRaisesRegex(ValueError, "Undefined inner"):
                    s.handle("calculate", "sin(artanh(one()))")
            finally:
                s.db.close()

    def test_block_recovery(self):
        from engine import unrank
        from populate import gpu_inputs

        data = generate(("half(" * 15 + "1" + ")" * 15, [30]))
        for row in data["rows"]:
            n = len(row["checks"])
            pieces = gpu_inputs([row])[n:]
            self.assertTrue(all(len(p["word"]) <= 118 for p in pieces))
            self.assertEqual(
                "".join(unrank(p["cell"], p["rank"]) for p in pieces),
                row["word"] + row["live"]["word"],
            )
