#!/usr/bin/env python3
"""Name the arduino-lint rules that failed, as GitHub error annotations.

The ``lint`` job runs arduino/arduino-lint-action, whose only annotation is
"process failed with exit code 1" (#5693). The action also writes a JSON
report; this reads it and emits one ``::error`` per failed ERROR-level rule.

    uv run --no-project python -m ci.report_arduino_lint arduino-lint-report.json
"""

import argparse
import sys
from dataclasses import dataclass
from pathlib import Path

from ci.util.github_env import report_failure
from ci.util.json_types import JsonObject, as_object, get_str, load_json


_TITLE = "arduino-lint"


@dataclass
class RuleFailure:
    project: str
    rule_id: str
    brief: str
    message: str


class _Args(argparse.Namespace):
    report: Path = Path()


def _get_objects(obj: JsonObject, key: str) -> list[JsonObject]:
    value = obj.get(key)
    if not isinstance(value, list):
        return []
    return [as_object(item) for item in value]


def find_rule_failures(report: JsonObject) -> list[RuleFailure]:
    """Return every rule that failed at ERROR level, in report order."""
    return [
        RuleFailure(
            project=get_str(project, "path"),
            rule_id=get_str(rule, "ID"),
            brief=get_str(rule, "brief"),
            message=get_str(rule, "message"),
        )
        for project in _get_objects(report, "projects")
        for rule in _get_objects(project, "rules")
        if get_str(rule, "result") == "fail" and get_str(rule, "level") == "ERROR"
    ]


def _report(title: str, message: str) -> None:
    print(f"{title}: {message}")
    report_failure(title, message)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("report", type=Path)
    args = parser.parse_args(argv, namespace=_Args())

    if not args.report.is_file():
        _report(_TITLE, f"failed before writing {args.report}; see the job log.")
        return 0

    report = as_object(load_json(args.report.read_text(encoding="utf-8")))
    failures = find_rule_failures(report)
    for failure in failures:
        _report(
            f"{_TITLE} {failure.rule_id} ({failure.brief})",
            f"{failure.project}: {failure.message}",
        )
    if not failures:
        _report(_TITLE, "failed, but its report lists no failed ERROR rule.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
