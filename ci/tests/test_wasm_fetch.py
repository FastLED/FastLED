"""Run the production Emscripten JS library against a real local Node server."""

import os
from pathlib import Path

import pytest
from running_process import RunningProcess

from ci.wasm_build import compile_sketch
from ci.wasm_flags import get_link_flags


def test_compile_sketch_uses_resolved_scratch_include() -> None:
    root = Path(__file__).resolve().parents[2] / ".build" / "wasm-fetch-path-test"
    sketch = root / "scratch" / "UniqueFetchScratch.ino"
    sketch.parent.mkdir(parents=True, exist_ok=True)
    sketch.write_text("// local scratch fixture\n")
    wrapper = root / "UniqueFetchScratch_wrapper.cpp"
    wrapper.write_text(f'#include "{sketch}"\n')
    archive = root / "ci/meson/wasm/libfastled.a"
    archive.parent.mkdir(parents=True, exist_ok=True)
    archive.write_bytes(b"")
    obj = root / "sketch.o"
    obj.write_bytes(b"")
    assert compile_sketch(wrapper, root, root, "quick") == obj


def test_wasm_fetch_library() -> None:
    # A failed transfer-buffer allocation must return zero, not abort WASM.
    assert "-sABORTING_MALLOC=0" in get_link_flags()
    root = Path(__file__).resolve().parents[2]
    cert_dir = root / ".build" / "wasm-fetch-test"
    cert_dir.mkdir(parents=True, exist_ok=True)
    cert = cert_dir / "cert.pem"
    key = cert_dir / "key.pem"
    RunningProcess.run(
        [
            "openssl",
            "req",
            "-x509",
            "-newkey",
            "rsa:2048",
            "-nodes",
            "-keyout",
            str(key),
            "-out",
            str(cert),
            "-days",
            "1",
            "-subj",
            "/CN=localhost",
            "-addext",
            "subjectAltName=IP:127.0.0.1,DNS:localhost",
        ],
        cwd=root,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        check=True,
    )
    env = dict(os.environ)
    env["NODE_EXTRA_CA_CERTS"] = str(cert)
    result = RunningProcess.run(
        ["node", "tests/wasm/fetch_bridge.cjs", str(cert), str(key)],
        cwd=root,
        env=env,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=30,
        check=False,
    )
    assert result.returncode == 0, result


def test_link_cache_is_per_sketch_and_stale_glue_forces_link(
    monkeypatch: "pytest.MonkeyPatch",
) -> None:
    from ci import wasm_build

    root = Path(__file__).resolve().parents[2] / ".build/wasm-fetch-link-test"
    archive = root / "ci/meson/wasm/libfastled.a"
    archive.parent.mkdir(parents=True, exist_ok=True)
    archive.write_bytes(b"archive")
    seen: list[Path] = []

    def fast_link(
        sketch: Path,
        cached: Path,
        cache: Path,
        mode: str,
        library: Path | None = None,
        verbose: bool = False,
    ) -> bool:
        seen.append(cache)
        return True

    def copy_output(cache: Path, output: Path) -> None:
        pass

    monkeypatch.setattr(wasm_build, "_fast_link", fast_link)
    monkeypatch.setattr(wasm_build, "_copy_linked_output", copy_output)
    monkeypatch.setattr(wasm_build, "_js_glue_fingerprint_matches", lambda path: False)
    for name in ("FetchProbe", "Blink"):
        cache = root / name
        cache.mkdir(parents=True, exist_ok=True)
        obj = cache / "sketch.o"
        obj.write_bytes(b"object")
        (cache / "fastled.js").write_text("stale cached glue")
        (cache / "fastled.wasm").write_bytes(b"old wasm")
        assert wasm_build.link_wasm(obj, root, cache, cache / "output.js", "quick")
    assert seen == [root / "FetchProbe/link", root / "Blink/link"]
