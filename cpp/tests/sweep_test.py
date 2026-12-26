"""Checks that `tools/sweep.py` names what got worse, and does not hide what was cut off."""
import contextlib
import io
import os
import sys
import tempfile
import types
import unittest

sys.dont_write_bytecode = True
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import sweep


def report(missed=0, code=1000, wrong=0, end="exit 0, 1.0 s, limit 600 s", incomplete=False):
    return (f"GAME: executed 500 distinct ROM instructions, 1 found (1.00%), {missed} missed, 0 thought impossible; "
            f"analysis found {code} (900 without guessing), 0 overlap{'; INCOMPLETE' if incomplete else ''}\n"
            f"  registers: 10 of 20 known, {wrong} of those wrong (0.00%)\n"
            "  pointers: 9 used, 5 right (1 of them one address, 0 an estimate; median 1 addresses), 0 wrong, 4 unknown\n"
            f"\n{end}\n")


class Sweep(unittest.TestCase):
    def compare(self, first, second):
        """What `compare --gate` prints, and whether it lets the second build through."""
        with tempfile.TemporaryDirectory() as folder:
            for name, reports in (("a", first), ("b", second)):
                os.mkdir(os.path.join(folder, name))
                for rom, text in reports.items():
                    with open(os.path.join(folder, name, rom + ".txt"), "w", encoding="utf-8") as f:
                        f.write(text)
            out, passed = io.StringIO(), True
            with contextlib.redirect_stdout(out):
                try:
                    sweep.compare(types.SimpleNamespace(first=os.path.join(folder, "a"), second=os.path.join(folder, "b"), gate=True))
                except SystemExit as e:
                    passed = not e.code
            return out.getvalue(), passed

    def test_the_same_or_better_passes(self):
        self.assertTrue(self.compare({"x": report(missed=5)}, {"x": report(missed=5)})[1])
        self.assertTrue(self.compare({"x": report(missed=5)}, {"x": report(missed=0)})[1])

    def test_one_loss_is_named_even_if_the_sum_is_better(self):
        text, passed = self.compare({"x": report(missed=5000), "y": report(missed=100)}, {"x": report(), "y": report(missed=2000)})
        self.assertFalse(passed)
        self.assertIn("y: missed 100 -> 2000", text)
        self.assertNotIn("x: missed", text)

    def test_wrong_claims_and_growth_are_named(self):
        text, passed = self.compare({"x": report()}, {"x": report(wrong=1, code=2000)})
        self.assertFalse(passed)
        self.assertIn("x: wrong registers 0 -> 1", text)
        self.assertIn("x: code 1000 -> 2000", text)

    def test_what_was_cut_off_is_named_and_not_added_up(self):
        for cut in (report(missed=7, incomplete=True), "\nstopped after 600 s, 600.2 s\n"):
            text, passed = self.compare({"x": report(), "y": report()}, {"x": cut, "y": report()})
            self.assertFalse(passed)
            self.assertIn("x: done -> cut off", text)
            self.assertIn("2 and 1 ROMs finished, 1 by both", text)

    def test_nothing_in_common_does_not_pass(self):
        self.assertFalse(self.compare({"x": report()}, {"y": report()})[1])

    def test_only_a_longer_limit_tries_again(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "x.txt")
            for text, limit, done in ((report(), 9000, True), (report(end="exit 0, 12.3 s"), 9000, True),
                                      (report(incomplete=True), 600, True), (report(incomplete=True), 601, False),
                                      ("\nstopped after 600 s, 600.2 s\n", 600, True), ("\nexit 1, 0.1 s\n", 600, False)):
                with open(path, "w", encoding="utf-8") as f:
                    f.write(text)
                self.assertEqual(sweep.finished(path, limit), done, text)


if __name__ == "__main__":
    unittest.main()
