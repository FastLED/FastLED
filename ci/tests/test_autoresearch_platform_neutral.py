"""AutoResearch must stay platform neutral (#4720).

A preprocessor branch on a chip or core macro belongs in the core library.
A line may stay when it says why:
``// ok platform specific - <reason>``.
"""

import re
from pathlib import Path


_AUTORESEARCH = Path(__file__).resolve().parents[2] / "examples" / "AutoResearch"
_DIRECTIVE = re.compile(r"^\s*#\s*(ifdef|ifndef|if|elif|endif)\b")
_PLATFORM_MACRO = re.compile(
    r"\b(?:FL_IS_\w+|ARDUINO_\w+|FASTLED_ESP\w*|ESP32\w*|ESP8266|ESP_PLATFORM"
    r"|PICO_\w+|CONFIG_IDF_\w+|__AVR\w*__|__IMXRT\w*__"
    r"|__arm__|__aarch64__|__ARM_ARCH\w*|__riscv\w*|__XTENSA\w*__|__xtensa__"
    r"|__x86_64__|__i386__|__amd64__|_M_IX86|_M_X64|_M_AMD64|_M_ARM\w*)\b"
)
# Raw strings, plain literals, line comments and block comments.
_LITERAL_OR_COMMENT = re.compile(
    r'R"([^\s()\\]*)\(.*?\)\1"|"(?:\\.|[^"\\\n])*"'
    r"|'(?:\\.|[^'\\\n])'"
    r"|//(?:\\\n|[^\n])*|/\*.*?\*/",
    re.DOTALL,
)
_MARKER = re.compile(r"//\s*ok platform specific - \S+")


def find_unmarked_platform_branches(text: str) -> list[int]:
    """Return the lines of platform branches without a reason.

    The reason on an ``#if`` also covers the ``#elif`` lines of that block.
    """
    # Keep the line numbers and the reasons; blank out block comments and raw strings.
    text = _LITERAL_OR_COMMENT.sub(
        lambda m: (
            re.sub(r"[^\n\\]", " ", m[0]) if m[0].startswith(("/*", "R")) else m[0]
        ),
        text,
    )
    found: list[int] = []
    explained: list[bool] = []
    lines = text.splitlines()
    index = 0
    while index < len(lines):
        start = index
        while lines[index].endswith("\\") and index + 1 < len(lines):
            index += 1
        index += 1
        directive = "\n".join(lines[start:index])
        match = _DIRECTIVE.match(directive)
        if match is None:
            continue
        kind = match.group(1)
        if kind == "endif":
            explained.pop()
            continue
        has_reason = _MARKER.search(directive) is not None
        if kind == "elif":
            has_reason = has_reason or explained[-1]
        else:
            explained.append(has_reason)
        if not has_reason and _PLATFORM_MACRO.search(directive.split("//", 1)[0]):
            found.append(start + 1)
    return found


def test_finder_needs_a_reason_per_block() -> None:
    text = """#if defined(FL_IS_RP)
#elif defined(A) || \\
    defined(FL_IS_ESP_32C6)
#endif
#if defined(FL_IS_RP) // ok platform specific - PIO exists only on RP.
#elif defined(FL_IS_ESP32)
#if defined(FL_IS_STUB) // ok platform specific -
#endif
#endif
#if defined(A) // FL_IS_RP
#endif
#if defined(__riscv) && __riscv_xlen == 32
#elif defined(_M_X64)
#endif
#if defined(__ARM_FEATURE_IDIV) || defined(__ARM_NEON)
#endif
#if FEATURE /* __riscv */ && \\
    OTHER /* two
#if defined(FL_IS_RP)
lines */
#endif
#if FEATURE // see /* below
#elif __ARM_ARCH >= 7 /* why */ // ok platform specific - an example.
#elif defined(__ARM_ARCH_7EM__)
#endif
"""
    assert find_unmarked_platform_branches(text) == [1, 2, 7, 12, 13, 24]


def test_finder_ignores_comment_marks_in_literals() -> None:
    text = r"""const char* opening = "\"/*";
#if defined(FL_IS_RP)
#endif
const char* closing = "*/";
char quote = '"'; /* "
#if defined(FL_IS_RP)
*/
const char* raw = R"x(" /*
#if defined(FL_IS_RP)
)x";
#if defined(FL_IS_ESP32)
#endif
"""
    assert find_unmarked_platform_branches(text) == [2, 11]


def test_platform_branches_have_a_reason() -> None:
    unexpected: list[str] = []
    for path in sorted(_AUTORESEARCH.rglob("*")):
        if path.suffix not in {".cpp", ".h", ".hpp", ".ino"}:
            continue
        lines = find_unmarked_platform_branches(path.read_text(encoding="utf-8"))
        unexpected += [f"{path.relative_to(_AUTORESEARCH)}:{n}" for n in lines]
    assert unexpected == []
