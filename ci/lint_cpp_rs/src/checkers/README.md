# Rust C++ Linter Checker Layout

The Rust C++ linter keeps a single crate-level dispatch path in `lib.rs` through
`include!` so files are still read once by `MultiCheckerFileProcessor` and shared
with all applicable checkers. The implementation is split into small source
files so edits and reviews no longer happen inside one 7k-line file.

As of FastLED #3288 the Rust crate is the default lint path. The Python
checkers ported to Rust were removed from `ci/lint_cpp/` (see git history for
prior art); `ci/lint_cpp/` still holds `noexcept_checker.py` and
`driver_enable_define_checker.py`, and `bash lint --no-rust` still runs the
Python path through `ci/lint_cpp/run_all_checkers.py`. New checkers go here.
The Rust checker chunks are grouped by related policy area:

- `basic.rs`: serial printf, namespace use in examples, banned macros,
  allocation, static-in-header, include paths, and builtin memcpy checks.
- `preprocessor.rs`: weak attributes, banned defines/namespaces, `.cpp`
  include rules, `.cpp.hpp` include rules, implementation include rules,
  asm-js placement, reinterpret casts, pragma once, and ESP ROM printf.
- `runtime.rs`: sleep/thread/span/relative-include/FastLED-header/Arduino macro
  checks plus attribute, `FL_IS_*`, and numeric limit macro checks.
- `style.rs`: platform/raw pragma, raw noexcept, singleton, `std::`,
  example serial, namespace-after-include, and namespace declaration checks.
- `esp_noexcept.rs`: parse ESP source and SD adapters with tree-sitter C++ and require
  `FL_NO_EXCEPT` on function declarations and definitions, including inactive
  conditional branches and signature-generating macro bodies. Unparsed syntax
  fails rather than silently skipping a function.
- `platform_trampoline.rs`: namespace, platform include, trampoline, SIMD,
  `.cpp.hpp` header-pair, `_is_` header, IWYU pragma, and member-style checks.
- `types_and_tests.rs`: bare using, ctype, stdint, subdir namespace, unit test,
  and header-existence checks.
- `test_structure.rs`: test include-path, test path-structure,
  test aggregation, banned header, and namespace include checks.
- `platform_policy.rs`: native platform define, noexcept special member,
  enum-class, platform namespace, and logging-in-IRAM checks.
- `container_ptr.rs`: raw pointers into `fl::` containers (FastLED#3287) --
  hard-fail on non-contiguous containers, warn-only on contiguous ones.
- `libc_mirror.rs`: any function in `namespace fl` (or a sub-namespace) with a
  libc name must be a `template <typename FlLibcTag = void>` +
  `FASTLED_FORCE_INLINE` wrapper, so unqualified libc calls on fl types stay
  unambiguous (FastLED#4834). Hidden friends count; arithmetic-only libc
  names (`abs`, `div`, ...) only need to be templates; variables, types and
  unscoped enumerators directly in `fl` may not use a libc name; only
  `fl::libc_impl` is exempt and it may not define types (FastLED#4838). A
  function-like macro that starts a declaration in `fl` may not take a libc
  name as an argument, since its expansion is invisible to the scan
  (FastLED#4850). The
  name tables live in `lint_core/libc_reserved_names.rs`.
- `libc_backstop.rs`: structural pass. Every `FlLibcTag` wrapper under `src/`
  must be called unqualified in `tests/unit/fl/stl/adl_barrier.cpp`'s
  `libc_every_using_fl` block, and every wrapper with a `void*` parameter also
  in `libc_every_adl`; calls to names that are no longer wrappers fail
  (FastLED#4838).
- `adl_barrier.rs`: structural pass. No function may be declared directly in
  `fl` with the name of a function in `fl::adl_barrier`, and every barrier
  function must be called as `fl::name` in the "every adl_barrier name is
  reachable as fl::name" case of `tests/unit/fl/stl/adl_barrier.cpp` (FastLED#4851).
- `printable_escape.rs`: no numeric escape (`'\x7d'`, `'\175'`, `'\u007d'`) for a
  printable ASCII character in the files listed in `PRINTABLE_ESCAPE_FILES`;
  write `'}'`. Checkers that track scopes must read `code_only_lines()`, not
  raw text, so a brace in a literal never needs hiding.
- `int_template.rs`: bare `int` as a template argument in production code
  (FastLED#4540).
- `file_legal.rs`: `FASTLED-FILE-LEGAL-BEGIN/END` header checks; the policy is in `ci/lint_cpp_rs/file_legal_policy.yaml`.
- `macro_prefix.rs`: new FastLED-owned macros must use the `FL_` prefix; the
  `FASTLED_*` names kept in the centralized amnesty are grandfathered.
- `esp_architecture.rs` and `esp_dependencies.rs`: ESP architecture policy and
  the native ESP include closure. Both inspect every branch, including
  inactive `#if` blocks, rather than preprocessing.
- `bare_legacy.rs`: single-line regex bans ported from the former Python checkers.
- `public_settings.rs`: public settings pattern check (FastLED#3297).
- `unity_build.rs` and `unity_build_files.rs`: unity-build structural pass and
  the `src/fl/build/` build-file checks.
- `structural_passes.rs`: checks that walk the filesystem once per lint run
  instead of per file.
- `singleton_elision.rs`: flags file- and namespace-scope variables that should
  be wrapped in `fl::Singleton<T>`.
- `prefer_constexpr.rs`: flags namespace-scope integer constants that should be
  `constexpr`.
- `r1_cleanup.rs`: requires `cleanup_R1()` on every reachable exit after a
  `*_LEAVING_R1_DIRTY` call (AVR).
