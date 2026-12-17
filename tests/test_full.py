import os
import unittest

from atlas import Atlas
from nested import calculate_tree, refine


class Full(unittest.TestCase):
    @unittest.skipUnless(os.getenv("SHADOWS_GRAPH"), "optional snapshot")
    def test_atlas(self):
        a = Atlas(os.environ["SHADOWS_GRAPH"])
        self.addCleanup(a.db.close)
        self.assertEqual((a.nodes, a.edges), (4226230, 4561662))
        self.assertEqual(sum(r["count"] * r["arity"] for r in a.rows), a.edges)
        for r in a.rows:
            for index in [0, r["count"] - 1]:
                x = a.pick(r["arity"], index)
                self.assertEqual(len(x["links"]), r["arity"])
                self.assertTrue(x["entity"])
                for j, edge in enumerate(x["links"]):
                    v = a.locate(edge["edge"])
                    self.assertEqual(
                        (v["occurrence"], v["slot"], v["arity"]), (index, j, r["arity"])
                    )

    def test_tree(self):
        r = calculate_tree("sin(avg(sqr(1/2),sqrt(1/4)))", 90)
        self.assertEqual(len(r["rows"]), 4)
        self.assertTrue(r["classes"]["stable"])

    def test_classes(self):
        self.assertTrue(refine([(-1, "D"), (0, "T"), (0, "D")], 30)["stable"])

    def test_complex(self):
        for s in ["exp(i()*pi())", "i()*i()", "cos(pi())"]:
            rows = calculate_tree(s)["rows"]
            for row in rows:
                from fractions import Fraction

                z = complex(row["raw"]) if "j" in row["raw"] else Fraction(row["raw"])
                self.assertLess(abs(z + 1), 1e-6)

    def test_invert_without_source(self):
        from nested import parse, recover_tree

        expr = "sin(avg(1/2,3/4))"
        for row in calculate_tree(expr)["rows"]:
            del row["source"]
            self.assertEqual(recover_tree(row), parse(expr))
            row["segments"][-1]["children"] = []
            with self.assertRaises(ValueError):
                recover_tree(row)
