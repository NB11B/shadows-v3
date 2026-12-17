import tempfile
import unittest
from pathlib import Path

from engine import MAP, calculate, unrank
from worker import Session


class Persistence(unittest.TestCase):
    def test_session(self):
        with tempfile.TemporaryDirectory() as d:
            s = Session(Path(d))
            self.assertEqual(len(s.search("7/10")["matches"]), 36)
            self.assertEqual(
                sum("proof" in x for x in s.search("2,0,1,2#0")["matches"]), 311
            )
            a = s.handle("solve", "7/10")["matches"]
            self.assertEqual(len(s.search("")["matches"]), 0)
            for _ in range(2):
                s.handle("accept", a[0]["word"])
            s.db.close()
            s = Session(Path(d))
            self.assertEqual(len(s.search("")["matches"]), 1)
            self.assertEqual(s.handle("calculate", "1/(2/3)")["value"], "3/2")
            s.db.close()

    def test_history(self):
        r = calculate("1/5+1/2*1")["live"]
        self.assertEqual(r["ports"], [7, 10])
        self.assertEqual(r["word"], "DBTDDBBBTDDDDDDDB")
        self.assertEqual(r["events"][1], ["B", 3, [3, 4]])

    def test_map(self):
        self.assertEqual(len(MAP["operators"]), 36)
        for o in MAP["operators"]:
            self.assertEqual(len(o["lanes"]), 4)
            for lane in o["lanes"]:
                for w, a in [("surface", "address"), ("frame", "frame_address")]:
                    self.assertEqual(unrank(lane[a]["cell"], lane[a]["rank"]), lane[w])


class Replay(unittest.TestCase):
    def test_lookup(self):
        with tempfile.TemporaryDirectory() as d:
            s = Session(Path(d))
            r = s.handle("calculate", "1/5+1/2*1")
            self.assertEqual(
                s.search("live:" + r["live"]["word"])["matches"][0]["word"], r["word"]
            )
            for x in s.search("7/10")["matches"]:
                self.assertEqual(s.handle("inspect", x["word"])["value"], "7/10")
            s.db.close()
