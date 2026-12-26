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

        self.assertEqual(numbers(header), (valid, invalid, valid + invalid))

        # The ranking repeats some results under different headings.
        ids = []
        totals = [0, 0, 0]
        blocks = results.split("\n\n")
        for block in blocks:
            if not block.startswith("Nave:"):
                continue
            worker, hits, misses, healing, score = numbers(block)
            ids.append(worker)
            self.assertEqual(score, hits - healing)
            for index, count in enumerate((hits, misses, healing)):
                self.assertGreaterEqual(count, 0)
                totals[index] += count

        self.assertCountEqual(ids, range(ships))
        self.assertEqual(tuple(totals), expected)
        self.assertEqual(numbers(blocks[-1]), (*expected, sum(expected)))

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
