"""The profile report must keep the targets of one run apart."""

from __future__ import annotations

import json
import tempfile
import unittest
from pathlib import Path

from ci.profile.parse_results import ResultAnalyzer


Record = dict[str, str | int | float]


def _record(target: str, variant: str, ns_per_call: float) -> Record:
    return {
        "variant": variant,
        "target": target,
        "total_calls": 1,
        "total_time_ns": int(ns_per_call),
        "ns_per_call": ns_per_call,
        "calls_per_sec": 1e9 / ns_per_call,
    }


def _analyze(records: list[Record]) -> ResultAnalyzer:
    with tempfile.TemporaryDirectory() as folder:
        results_file = Path(folder) / "results.json"
        results_file.write_text(json.dumps(records), encoding="utf-8")
        analyzer = ResultAnalyzer(results_file)
        analyzer.load_results()
        return analyzer


class TestProfileReport(unittest.TestCase):
    def test_targets_are_compared_separately(self) -> None:
        analyzer = _analyze(
            [
                _record("small", "scalar", 20.0),
                _record("small", "selected", 10.0),
                _record("large", "scalar", 4000.0),
                _record("large", "selected", 1000.0),
            ]
        )
        data = analyzer.export_for_ai()
        self.assertEqual(data["targets"]["small"]["speedup"], 2.0)
        self.assertEqual(data["targets"]["large"]["speedup"], 4.0)
        self.assertEqual(data["targets"]["small"]["variants"]["scalar"]["count"], 1)
        report = analyzer.generate_report()
        self.assertIn("# Performance Comparison: small", report)
        self.assertIn("# Performance Comparison: large", report)

    def test_one_target_keeps_the_flat_format(self) -> None:
        analyzer = _analyze(
            [_record("only", "scalar", 20.0), _record("only", "selected", 10.0)]
        )
        data = analyzer.export_for_ai()
        self.assertEqual(data["target"], "only")
        self.assertEqual(data["speedup"], 2.0)


if __name__ == "__main__":
    unittest.main()
