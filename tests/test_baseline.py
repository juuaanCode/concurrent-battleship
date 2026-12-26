"""Run with BATTLESHIP=/path/to/battleship python3 tests/test_baseline.py."""

import os
import re
import subprocess
import tempfile
import unittest
from pathlib import Path


def numbers(text):
    return tuple(map(int, re.findall(r"-?\d+", text)))


class Baseline(unittest.TestCase):
    binary = Path(os.environ.get("BATTLESHIP", "./battleship")).resolve()

    def check_run(self, data, capacity, ships, valid, invalid, expected):
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "input"
            report = Path(directory) / "output"
            source.write_bytes(data)
            subprocess.run(
                [self.binary, source, report, str(capacity), str(ships)],
                check=True,
                timeout=5,
            )
            header, results = report.read_text(encoding="utf-8").split("\n", 1)

        self.assertEqual(
            header,
            f"Producer: {valid} valid tokens, {invalid} invalid tokens, total: {valid + invalid}",
        )
        self.assertIn("SUMMARY", results)
        self.assertIn(f"Total units consumed: {sum(expected)}", results)

        # The ranking repeats some results under different headings.
        ids = []
        active = []
        totals = [0, 0, 0]
        blocks = results.split("\n\n")
        for block in blocks:
            if not block.startswith("Ship:"):
                continue
            self.assertEqual(
                [line.strip().split(":")[0] for line in block.splitlines()],
                ["Ship", "Hits", "Misses", "Healing units", "Score"],
            )
            worker, hits, misses, healing, score = numbers(block)
            ids.append(worker)
            if hits or misses or healing:
                active.append((score, worker))
            self.assertEqual(score, hits - healing)
            for index, count in enumerate((hits, misses, healing)):
                self.assertGreaterEqual(count, 0)
                totals[index] += count

        self.assertCountEqual(ids, range(ships))
        self.assertEqual(tuple(totals), expected)
        self.assertEqual(numbers(blocks[-1]), (*expected, sum(expected)))

        ranking = [block for block in blocks if block.startswith(("Winner:", "Runner-up:"))]
        expected_ids = [worker for _, worker in sorted(active)[:2]]
        self.assertEqual([numbers(block)[0] for block in ranking], expected_ids)
        for label, block in zip(("Winner", "Runner-up"), ranking):
            self.assertTrue(block.startswith(label + ":"))
        return len(active)

    def test_ties_and_stress(self):
        # Every active worker has score zero on a stream of misses.
        participants = [self.check_run(b" " * 512, 1, 8, 512, 0, (0, 512, 0))
                        for _ in range(5)]
        self.assertGreater(max(participants), 1)
        for _ in range(5):
            self.check_run(b"* b3" * 256, 3, 12, 768, 0, (256, 256, 768))

    def test_failures(self):
        def reject(*args):
            run = subprocess.run([self.binary, *args], capture_output=True, timeout=5)
            self.assertEqual(run.returncode, 1, run.stderr)
            self.assertTrue(run.stderr)
            self.assertNotIn(b"Sanitizer", run.stderr)

        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "input"
            report = Path(directory) / "report"
            source.write_bytes(b"* b3")
            reject()
            for value in ("", "0", "-1", "3x", "2147483648", "9" * 50):
                reject(source, report, value, "1")
                reject(source, report, "1", value)
            self.assertFalse(report.exists())
            reject(report, source, "1", "4")
            reject(source, directory, "1", "4")
            reject(directory, report, "1", "4")
            reject(source, "/dev/full", "1", "4")
            alias = Path(directory) / "alias"
            os.link(source, alias)
            link = Path(directory) / "link"
            link.symlink_to(source)
            for path in (source, alias, link):
                reject(source, path, "1", "4")
                self.assertEqual(source.read_bytes(), b"* b3")

    def test_consumption(self):
        # Bytes, buffer capacity, ships, valid and invalid tokens, consumed units
        # (hits, misses, healing). Spaces are significant.
        cases = [
            (b"", 1, 3, 0, 0, (0, 0, 0)),
            (b"x\nb4", 2, 2, 0, 3, (0, 0, 0)),
            (b"*b", 1, 4, 1, 1, (1, 0, 0)),
            (b" **  ", 2, 1, 5, 0, (2, 3, 0)),
            (b"b1", 1, 1, 1, 0, (0, 0, 1)),
            (b"b2", 1, 4, 1, 0, (0, 0, 2)),
            (b"* b3", 1, 5, 3, 0, (1, 1, 3)),
            (b"b3*x b2b1*", 3, 3, 6, 1, (2, 1, 6)),
        ]
        for case in cases:
            with self.subTest(case=case):
                self.check_run(*case)


if __name__ == "__main__":
    unittest.main()
