"""Shared sanitizer environment setup for unit and example runners."""

import os
import sys
from pathlib import Path

from ci.util.timestamp_print import ts_print as _ts_print


_LD_SO_PRELOAD = Path("/etc/ld.so.preload")


def _has_system_preload() -> bool:
    """Return True when /etc/ld.so.preload injects a library (e.g. libeatmydata)."""
    try:
        return bool(_LD_SO_PRELOAD.read_text(encoding="utf-8").strip())
    except OSError:
        return False


def _split_asan_options(asan_options: str) -> list[str]:
    """Split ASAN_OPTIONS on unquoted ':' or whitespace delimiters."""
    tokens: list[str] = []
    current: list[str] = []
    quote: str | None = None
    for ch in asan_options:
        if quote is not None:
            current.append(ch)
            if ch == quote:
                quote = None
        elif ch in ("'", '"') and current and current[-1] == "=":
            quote = ch
            current.append(ch)
        elif ch == ":" or ch.isspace():
            if current:
                tokens.append("".join(current))
                current = []
        else:
            current.append(ch)
    if current:
        tokens.append("".join(current))
    return tokens


def _merge_asan_option(
    asan_options: str, key: str, value: str, *, replace: bool
) -> str:
    tokens = _split_asan_options(asan_options)
    prefix = f"{key}="
    if replace:
        tokens = [tok for tok in tokens if not tok.startswith(prefix)]
    elif any(tok.startswith(prefix) for tok in tokens):
        return ":".join(tokens)
    tokens.append(f"{key}={value}")
    return ":".join(tokens)


def setup_sanitizer_env(source_dir: Path, verbose: bool) -> None:
    """Configure platform-compatible ASan/LSan options for debug builds."""
    from clang_tool_chain import (
        prepare_sanitizer_environment,  # noqa: PLC0415 - lazy: ~60ms on non-debug
    )

    sanitizer_env = prepare_sanitizer_environment(
        base_env=os.environ.copy(),
        compiler_flags=["-fsanitize=address"],
    )

    if sys.platform == "darwin":
        # Apple's Xcode ASan runtime on the macos-26 runner rejects
        # detect_leaks=1 before main() with "not supported on this platform."
        # LeakSanitizer is therefore unavailable on this runtime; keep all ASan
        # and UBSan instrumentation active while disabling only that option.
        sanitizer_env["ASAN_OPTIONS"] = _merge_asan_option(
            sanitizer_env.get("ASAN_OPTIONS", ""),
            "detect_leaks",
            "0",
            replace=True,
        )
    elif sys.platform.startswith("linux") and _has_system_preload():
        # Container runners that preload libeatmydata via /etc/ld.so.preload
        # place it ahead of libclang_rt.asan.so in the dynamic linker list,
        # triggering ASan's startup link-order abort under -shared-libasan.
        sanitizer_env["ASAN_OPTIONS"] = _merge_asan_option(
            sanitizer_env.get("ASAN_OPTIONS", ""),
            "verify_asan_link_order",
            "0",
            replace=False,
        )

    os.environ.update(sanitizer_env)

    lsan_suppressions = source_dir / "tests" / "lsan_suppressions.txt"
    if sys.platform != "darwin" and lsan_suppressions.exists():
        existing_lsan = os.environ.get("LSAN_OPTIONS", "")
        suppression_opt = f"suppressions={lsan_suppressions}"
        if existing_lsan:
            os.environ["LSAN_OPTIONS"] = f"{existing_lsan}:{suppression_opt}"
        else:
            os.environ["LSAN_OPTIONS"] = suppression_opt

    if verbose:
        symbolizer_path = sanitizer_env.get("ASAN_SYMBOLIZER_PATH")
        if symbolizer_path:
            _ts_print(f"[MESON] Set ASAN_SYMBOLIZER_PATH={symbolizer_path}")
