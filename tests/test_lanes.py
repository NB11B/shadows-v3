import unittest

from engine import unrank
from lanes import OPS, evaluate, parse_call
from ontology import construction


class LaneTests(unittest.TestCase):
    def test_all(self):
        for name in OPS:
            with self.subTest(name=name):
                rows = evaluate(name, "3/2" if name == "arcosh" else "1/2", "3/4")
                self.assertEqual(len(rows), 4)
                for r in rows:
                    self.assertEqual(r["operator"], name)
                    self.assertEqual(parse_call(r["source"])[0], name)
                    self.assertTrue(r["live"]["events"])
                    (link,) = construction(r)
                    lane = OPS[name]["lanes"][r["index"]]
                    self.assertEqual(link["catalog"], OPS[name]["entity"])
                    self.assertEqual(unrank(link["cell"], link["rank"]), lane["frame"])

    def test_guard(self):
        for name, x in [
            ("ln", "0"),
            ("artanh", "1"),
            ("logₓ(y)", "1"),
            ("arcosh", "1/2"),
        ]:
            with self.assertRaises(ValueError):
                evaluate(name, x, "1/2")


class Integration(unittest.TestCase):
    def test_inverse_bindings(self):
        import tempfile
        from pathlib import Path

        from worker import Session

        with tempfile.TemporaryDirectory() as tmp:
            s = Session(Path(tmp))
            for arg in ["sin(1/3)", "sin(1/2)", "log(2,8)", "i()", "arcosh(1)"]:
                rows = s.handle("calculate", arg)["rows"]
                for r in rows:
                    for key in [r["value"], r["word"], r["live"]["word"]]:
                        self.assertTrue(
                            any(
                                h.get("x") == r["x"]
                                and h.get("lane") == r["lane"]
                                and h.get("operator") == r["operator"]
                                for h in s.search(key)["matches"]
                            )
                        )
            s.db.close()

    def test_numeric_inverse(self):
        from lanes import invert

        for op in OPS:
            with self.subTest(op=op):
                x = "3/2" if op == "arcosh" else "1/2"
                rows = evaluate(op, x, "3/4")
                recovered = invert(op, rows[0]["value"], "3/4")
                self.assertEqual(
                    [r["raw"] for r in rows], [r["raw"] for r in recovered]
                )
