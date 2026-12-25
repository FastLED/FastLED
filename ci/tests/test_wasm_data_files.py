"""`files.json` must only promise files the served output directory holds.

The frontend fetches every entry relative to index.html and refuses to run
setup() when one fails, so a listed-but-missing file stops the sketch.
"""

from pathlib import Path

import pytest

import ci.wasm_build as wasm_build
from ci.util.json_types import as_object, get_str, load_json


def _make_sketch(root: Path) -> Path:
    sketch = root / "Demo"
    (sketch / "data" / "maps").mkdir(parents=True)
    (sketch / "Demo.ino").write_text("", encoding="utf-8")
    (sketch / "data" / "screenmap.json").write_text('{"map": {}}', encoding="utf-8")
    (sketch / "data" / "maps" / "b.csv").write_text("1,2\n", encoding="utf-8")
    (sketch / "data" / "video.rgb.lnk").write_text("{}", encoding="utf-8")
    return sketch


@pytest.mark.parametrize("output_name", ["Demo/fastled_js", "Demo/web", "out"])
def test_listed_data_files_are_served(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, output_name: str
) -> None:
    sketch = _make_sketch(tmp_path)
    output = tmp_path / output_name
    output.mkdir()
    monkeypatch.setattr(wasm_build, "resolve_example_dir", lambda _name: sketch)

    # Twice: an incremental build must not pick up its own copies.
    for _ in range(2):
        wasm_build.generate_manifest("Demo", output)
        listed = load_json((output / "files.json").read_text(encoding="utf-8"))
        assert isinstance(listed, list)
        entries = [as_object(item) for item in listed]
        assert sorted(get_str(e, "path") for e in entries) == [
            "data/maps/b.csv",
            "data/screenmap.json",
        ]
        for entry in entries:
            path = get_str(entry, "path")
            served = output / path
            assert served.read_bytes() == (sketch / path).read_bytes()
            assert served.stat().st_size == entry["size"]


def test_rebuild_refreshes_an_edited_data_file(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    sketch = _make_sketch(tmp_path)
    output = tmp_path / "fastled_js"
    output.mkdir()
    monkeypatch.setattr(wasm_build, "resolve_example_dir", lambda _name: sketch)
    wasm_build.generate_manifest("Demo", output)
    (sketch / "data" / "screenmap.json").write_text('{"map": 1}', encoding="utf-8")
    wasm_build.generate_manifest("Demo", output)
    assert (output / "data" / "screenmap.json").read_text(
        encoding="utf-8"
    ) == '{"map": 1}'
