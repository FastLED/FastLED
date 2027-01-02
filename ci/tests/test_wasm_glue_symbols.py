"""Code-only edits can fast link; imports and exported definitions cannot."""

from dataclasses import dataclass
from pathlib import Path

import pytest
from running_process import CompletedProcess

from ci import wasm_build


@dataclass
class NmEntries:
    nm: str = "test-emnm"


@pytest.mark.parametrize("added", ["new_fetch U", "new_keepalive T 0 1"])
def test_symbol_surface_controls_fast_link(
    monkeypatch: pytest.MonkeyPatch,
    capsys: pytest.CaptureFixture[str],
    added: str,
) -> None:
    root = (
        wasm_build.PROJECT_ROOT / ".build" / "test-wasm-glue-symbols" / added.split()[0]
    )
    root.mkdir(parents=True, exist_ok=True)
    obj = root / "sketch.o"
    library = root / "lib.a"
    obj.write_bytes(b"first body")
    library.write_bytes(b"library")
    symbols = ["existing U\nloop T 0 1\nsetup T 1 1\n"]

    def resolve(project: Path) -> NmEntries:
        return NmEntries()

    def run(cmd: list[str], **kwargs: object) -> CompletedProcess[str]:
        return CompletedProcess(
            cmd, 0, stdout=symbols[0] if cmd[0] == "test-emnm" else ""
        )

    from ci.meson import build_config

    monkeypatch.setattr(build_config, "resolve_wasm_native_entries", resolve)
    monkeypatch.setattr(wasm_build.RunningProcess, "run", run)
    monkeypatch.setattr(wasm_build, "_js_glue_fingerprint_matches", lambda path: True)
    monkeypatch.setattr(
        wasm_build, "_link_environment_fingerprint_matches", lambda path, mode: True
    )
    original = wasm_build._glue_link_key(library, obj)
    assert original is not None
    (root / "wasm_ld_args.key").write_text(original)
    (root / "fastled_glue.js").write_text("cached JS")
    (root / "wasm_ld_args.json").write_text('["test-wasm-ld"]')
    (root / "libemscripten_js_symbols.so").write_bytes(b"stub")
    # Different body, size, timestamp, ordering and symbol addresses leave glue valid.
    obj.write_bytes(b"a different function body, same external symbols")
    symbols[0] = "setup T 100 20\nexisting U\nloop T 200 40\n"
    assert wasm_build._glue_link_key(library, obj) == original
    assert wasm_build._fast_link(obj, root / "fastled.wasm", root, "quick", library)
    assert "Fast linking" in capsys.readouterr().out
    symbols[0] += added + "\n"
    assert wasm_build._glue_link_key(library, obj) != original
    assert not wasm_build._fast_link(obj, root / "fastled.wasm", root, "quick", library)
    assert "invalidating linker cache" in capsys.readouterr().out
