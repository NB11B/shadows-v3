import unittest

from engine import address, calculate, decode, solve, unrank


class Engine(unittest.TestCase):
    def test_reference(self):
        r = calculate("1/5 + (1/2 * 1)")
        self.assertEqual(r["value"], "7/10")
        self.assertEqual(r["word"], "BDRBTDDBRRBBRBDBB")
        self.assertEqual(r["rank"], "6019114")
        self.assertEqual(decode(r["word"])[1], "7/10")

    def test_guards(self):
        for bad in ("1/0", "1/(2-2)", "print(1)", "True", "1.5", "a"):
            with self.assertRaises(ValueError):
                calculate(bad)

    def test_inverse(self):
        for word in ["TTD", "B", "RDBTDB", "DTBR" * 29]:
            self.assertEqual(unrank(*address(word)), word)
        with self.assertRaises(ValueError):
            unrank([1, 0, 0, 0], "1")

    def test_solver(self):
        r = solve("7/10")
        self.assertTrue(len(r["matches"]) > 1)
        self.assertTrue(all(x["value"] == "7/10" for x in r["matches"]))


if __name__ == "__main__":
    unittest.main()
