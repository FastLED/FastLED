"""Namespace-scope objects that need code at startup must be reported (#5785)."""

from pathlib import Path

import pytest

from ci.lint_cpp import run_all_checkers
from ci.tools import check_array_params, check_ast_combined, check_noexcept
from ci.tools.check_dynamic_init import GlobalHit
from ci.util.check_files import CheckerResults


TYPES = """
int runtime() noexcept;
namespace fl {
struct Vec { Vec() noexcept; ~Vec() noexcept; int* p; };
struct Dtor { ~Dtor() noexcept; };
struct Pod { int a; int b; };
struct Constant { constexpr Constant() noexcept : x(0) {} int x; };
}
"""


def globals_in(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    source: str,
    path: str = "src/fl/probe.cpp",
) -> dict[str, bool]:
    """Parse `source` with the real shared pass; map declaration text to `dynamic`."""
    clang_query = check_noexcept._find_clang_query()
    if not clang_query:
        pytest.skip("requires clang-query")
    file = tmp_path / path
    file.parent.mkdir(parents=True)
    file.write_text(TYPES + source, encoding="utf-8")
    for module in (check_ast_combined, check_noexcept, check_array_params):
        monkeypatch.setattr(module, "PROJECT_ROOT", tmp_path)
    hits = check_ast_combined._run_combined_clang_query(
        clang_query, path, ".*src.*"
    ).globals
    assert all(hit.path == path for hit in hits)
    return {hit.line_text: hit.dynamic for hit in hits}


@pytest.mark.parametrize(
    "decl",
    [
        "static fl::Vec v;",
        "static fl::Vec v{};",
        "fl::Vec v;",
        "namespace { fl::Vec v; }",
        "namespace fl { static Vec v; }",
        "static fl::Dtor v;",
        "static int v = runtime();",
    ],
)
def test_dynamic_initialization_is_reported(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, decl: str
) -> None:
    assert globals_in(tmp_path, monkeypatch, decl + "\n") == {decl: True}


@pytest.mark.parametrize(
    "decl",
    [
        "static int v = 3;",
        "static void* v = nullptr;",
        'static const char* v = "text";',
        "static fl::Pod v;",
        "static fl::Pod v = {1, 2};",
        "static fl::Constant v;",
    ],
)
def test_constant_initialization_is_proven_harmless(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, decl: str
) -> None:
    assert globals_in(tmp_path, monkeypatch, decl + "\n") == {decl: False}


def test_function_local_static_is_not_a_namespace_scope_object(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    source = "int f() noexcept { static fl::Vec v; return v.p != nullptr; }\n"
    assert globals_in(tmp_path, monkeypatch, source) == {}


def test_uninstantiated_variable_template_is_not_judged(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    assert globals_in(tmp_path, monkeypatch, "template <class T> T v{};\n") == {}


def test_source_opt_out_is_not_proof_of_constant_initialization(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    # `CFastLED FastLED;` uses this. Clang is silenced, so its silence there
    # proves nothing; after the POP it is judged again.
    source = """
#define FL_DISABLE_WARNING_PUSH _Pragma("clang diagnostic push")
#define FL_DISABLE_WARNING_POP _Pragma("clang diagnostic pop")
#define FL_DISABLE_WARNING_GLOBAL_CONSTRUCTORS \\
    _Pragma("clang diagnostic ignored \\"-Wglobal-constructors\\"")
FL_DISABLE_WARNING_PUSH
FL_DISABLE_WARNING_GLOBAL_CONSTRUCTORS
fl::Vec allowed;
FL_DISABLE_WARNING_PUSH
FL_DISABLE_WARNING_POP
fl::Vec allowed_after_nested_pop;
FL_DISABLE_WARNING_POP
static int counter = 0;
"""
    assert globals_in(tmp_path, monkeypatch, source) == {
        "static int counter = 0;": False
    }


def test_code_hidden_from_the_host_build_is_not_judged(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    source = "#ifdef ESP32\nstatic fl::Vec v;\nstatic int n = 0;\n#endif\n"
    assert globals_in(tmp_path, monkeypatch, source) == {}


@pytest.mark.parametrize(
    "source",
    [
        "// FL_LINT_ALLOW_GLOBAL(reason)\nstatic fl::Vec v;\n",
        "static fl::Vec v;  // FL_LINT_ALLOW_GLOBAL(reason)\n",
        "[[gnu::used]]\nstatic fl::Vec v;\n",
        "__attribute__((used))\nstatic\nfl::Vec v;\n",
        "// FL_LINT_ALLOW_GLOBAL(reason)\nstatic\nfl::Vec v;\n",
    ],
)
def test_existing_marker_suppresses_the_finding(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, source: str
) -> None:
    assert globals_in(tmp_path, monkeypatch, source) == {}


@pytest.mark.parametrize(
    "before",
    [
        "[[gnu::used]] static int a = 0;\n",
        "#define DECLARE(name) int name;\n[[gnu::used]] DECLARE(a)\n",
        # Must be rejected at once, not after trying every split of the name.
        f"#define {'FL_KEEP' * 40} int a\n{'FL_KEEP' * 40};\n",
    ],
)
def test_marker_on_another_declaration_does_not_carry(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, before: str
) -> None:
    source = before + "static fl::Vec v;\n"
    assert globals_in(tmp_path, monkeypatch, source)["static fl::Vec v;"] is True


def test_marker_does_not_carry_past_the_next_declaration(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    source = "// FL_LINT_ALLOW_GLOBAL(reason)\nstatic int a = 0;\nstatic fl::Vec v;\n"
    assert globals_in(tmp_path, monkeypatch, source) == {"static fl::Vec v;": True}


def test_third_party_is_not_reported(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    path = "src/third_party/probe.cpp"
    assert globals_in(tmp_path, monkeypatch, "static fl::Vec v;\n", path) == {}


def test_text_finding_is_dropped_only_where_proven_constant() -> None:
    text = CheckerResults()
    text.add_violation("/r/src/a.cpp", 1, "constant on the host")
    text.add_violation("/r/src/a.cpp", 2, "chip-only: the host never saw it")
    text.add_violation("/r/src/b.cpp", 1, "same line, other file")
    proven = CheckerResults()
    proven.add_violation("/r/src/a.cpp", 1, "constant-initialized")

    kept = run_all_checkers.drop_proven_constant(text, proven)

    assert {
        (path, line)
        for path, file in kept.violations.items()
        for line in [v.line_number for v in file.violations]
    } == {("/r/src/a.cpp", 2), ("/r/src/b.cpp", 1)}


def test_dynamic_hit_wins_when_translation_units_disagree() -> None:
    # A shared header can be constant in one TU and dynamic in another.
    constant = GlobalHit("src/a.h", 1, "T v;", dynamic=False)
    dynamic = GlobalHit("src/a.h", 1, "T v;", dynamic=True)
    for order in ([constant, dynamic], [dynamic, constant]):
        assert check_ast_combined.merge_global_hits(order) == [dynamic]
