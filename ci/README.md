This directory holds FastLED's continuous integration and developer tooling:
board and example build drivers, the lint suite, the meson/native test build,
agent hooks, and CI helper scripts.

## Running

Use the bash wrappers at the repository root. They call the Python code in this
directory through `uv`:

```bash
bash lint                                   # lint suite (ci/lint.py)
bash test                                   # test suite
bash compile <board> --examples <Example>   # build examples for one board (ci/ci-compile.py)
```

To call the board compiler directly (for example to see its options), run it
through `uv` from the repository root:

```bash
uv run python ci/ci-compile.py --help
uv run python ci/ci-compile.py uno --examples Blink
```

`ci/ci-compile` is a small bash wrapper that runs `ci-compile.py` from this
directory. Install `uv` with `pip install uv` if it is not available.

## Layout

- `lint.py`, `lint/`: the lint orchestrator and its stages. See `ci/lint/README.md`.
- `lint_cpp_rs/`: the Rust C++ checker (`fastled-lint`) that `bash lint` runs by default. See `ci/lint_cpp_rs/src/checkers/README.md`.
- `lint_cpp/`: the Python C++ checker path used with `bash lint --no-rust`, plus `noexcept_checker.py`.
- `hooks/`: agent hook scripts. See `ci/hooks/README.md`.
- `meson/`: the meson build integration. See `ci/meson/README.md`.
- `fingerprint/`: fingerprint caches for skipping unchanged work. See `ci/fingerprint/README.md`.
- `perf/`: header compile-time tracking. See `ci/perf/README.md`.
- `tools/gh/`: GitHub Actions failure scanners. See `ci/tools/gh/README.md`.
- `compiler/`: the example compiler (`argument_parser.py` defines the `ci-compile.py` options).
- `boards.py`, `build_commands.toml`: board definitions used by the compile tools.
- `tests/`: tests for the CI tooling. See `ci/tests/README.md`.
- `util/`: shared CI helpers. See `ci/util/README.md`.
- `js/`: JavaScript lint and build support. See `ci/js/README.md`.
- `docker_utils/`, `idf_app/`: container and ESP-IDF support (see each folder for details).
