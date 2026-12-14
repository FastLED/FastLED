"""Keep the lint implementation free of grandfathered Any diagnostics."""

from pathlib import Path

from ci.lint.basedpyright_any import BASELINE
from ci.util.json_types import as_object, get_object, load_json


def test_no_lint_baseline_entries() -> None:
    baseline = as_object(load_json(BASELINE.read_text(encoding="utf-8")))
    files = get_object(baseline, "files")
    assert "files" in baseline
    assert not [name for name in files if Path(name).is_relative_to("lint")]
