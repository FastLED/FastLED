"""Shared sanitizer environment setup for unit and example runners."""

import os
import sys
from pathlib import Path

from ci.meson import native_launchers
from ci.util.timestamp_print import ts_print as _ts_print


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


def _sanitizer_environment() -> dict[str, str]:
    env = os.environ.copy()
    symbolizer = native_launchers.resolve_soldr_tool("llvm-symbolizer")
    if symbolizer is None:
        # Other hosts and the alternate Linux provider still need their runtime paths.
        from clang_tool_chain import prepare_sanitizer_environment

        return prepare_sanitizer_environment(
            base_env=env, compiler_flags=["-fsanitize=address"]
        )

    env.setdefault("ASAN_SYMBOLIZER_PATH", symbolizer)
    if any(
        env.get(flag, "").lower() in ("1", "true", "yes")
        for flag in ("CLANG_TOOL_CHAIN_NO_AUTO", "CLANG_TOOL_CHAIN_NO_SANITIZER_ENV")
    ):
        return env

    env.setdefault("ASAN_OPTIONS", "fast_unwind_on_malloc=0:symbolize=1:detect_leaks=1")
    env.setdefault("LSAN_OPTIONS", "fast_unwind_on_malloc=0:symbolize=1")
    # Linux debug binaries link with -shared-libasan. Ask the same compiler
    # for its runtime so the loader never picks a different LLVM installation.
    runtime = native_launchers._soldr_print("--print-file-name=libclang_rt.asan.so")
    paths = env.get("LD_LIBRARY_PATH", "")
    directory = str(Path(runtime).parent)
    if paths.split(os.pathsep, 1)[0] != directory:
        env["LD_LIBRARY_PATH"] = directory + os.pathsep + paths if paths else directory
    return env


def setup_sanitizer_env(source_dir: Path, verbose: bool) -> None:
    """Configure platform-compatible ASan/LSan options for debug builds."""
    sanitizer_env = _sanitizer_environment()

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
