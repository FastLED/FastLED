"""Tests for ci/lint_cpp/rust_binary_cache.py content-based fingerprinting."""

from __future__ import annotations

import os
from pathlib import Path

import pytest

from ci.lint_cpp import rust_binary_cache


def test_fingerprint_ignores_mtime_only_changes(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """Touching a file without changing bytes must not invalidate the cache."""
    src_dir = tmp_path / "ci" / "lint_cpp_rs" / "src"
    src_dir.mkdir(parents=True)
    rs_file = src_dir / "main.rs"
    rs_file.write_text("fn main() {}\n", encoding="utf-8")

    monkeypatch.setattr(rust_binary_cache, "PROJECT_ROOT", tmp_path)
    monkeypatch.setattr(rust_binary_cache, "_SRC_DIR", src_dir)
    monkeypatch.setattr(rust_binary_cache, "_FINGERPRINT_INPUTS", ())

    fp1 = rust_binary_cache._compute_fingerprint()
    st = rs_file.stat()
    os.utime(
        rs_file, ns=(st.st_atime_ns + 1_000_000_000, st.st_mtime_ns + 1_000_000_000)
    )
    fp2 = rust_binary_cache._compute_fingerprint()
    assert fp1 == fp2

    rs_file.write_text("fn main() { /* changed */ }\n", encoding="utf-8")
    fp3 = rust_binary_cache._compute_fingerprint()
    assert fp3 != fp1
