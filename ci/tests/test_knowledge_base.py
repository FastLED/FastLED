"""Tests for the docs/knowledge/ lint."""

from pathlib import Path

from ci.lint import knowledge_base


CONCEPT = "---\ntype: concept\ntitle: A\ndescription: about a\n---\n\n# A\n"
INTRO = "---\ntype: index\ntitle: KB\ndescription: the base\n---\n\nIntro.\n\n"
EMPTY_INDEX = f"{INTRO}{knowledge_base.START}\n{knowledge_base.END}\n"


def _bundle(root: Path, **concepts: str) -> Path:
    (root / "index.md").write_text(EMPTY_INDEX, encoding="utf-8")
    for name, text in concepts.items():
        (root / f"{name}.md").write_text(text, encoding="utf-8")
    return root


def test_repo_knowledge_base_is_clean() -> None:
    assert knowledge_base.problems() == []


def test_fix_writes_sorted_list_and_keeps_the_rest(tmp_path: Path) -> None:
    other = CONCEPT.replace("title: A", "title: Z").replace("about a", "about z")
    root = _bundle(tmp_path, z=other, a=CONCEPT)
    assert "out of date" in knowledge_base.problems(root)[0]

    knowledge_base.fix(root)

    text = (root / "index.md").read_text(encoding="utf-8")
    listed = "- [A](a.md): about a\n- [Z](z.md): about z\n"
    assert text == (f"{INTRO}{knowledge_base.START}\n{listed}{knowledge_base.END}\n")
    assert knowledge_base.problems(root) == []


def test_edited_description_fails(tmp_path: Path) -> None:
    root = _bundle(tmp_path, a=CONCEPT)
    knowledge_base.fix(root)
    (root / "a.md").write_text(CONCEPT.replace("about a", "new"), encoding="utf-8")
    assert "out of date" in knowledge_base.problems(root)[0]


def test_missing_markers_fail(tmp_path: Path) -> None:
    root = _bundle(tmp_path, a=CONCEPT)
    (root / "index.md").write_text(INTRO, encoding="utf-8")
    assert "no concept list" in knowledge_base.problems(root)[0]


def test_bad_frontmatter_fails_and_fix_does_not_hide_it(tmp_path: Path) -> None:
    root = _bundle(tmp_path, a="# A\n", b='---\ntype:\ntitle: ""\n---\n')
    knowledge_base.fix(root)
    assert knowledge_base.problems(root) == [
        "a.md: no frontmatter (--- ... ---) at the top",
        "b.md: frontmatter has no non-empty `type`",
        "b.md: frontmatter has no non-empty `title`",
        "b.md: frontmatter has no non-empty `description`",
    ]


def test_issue_number_needs_quotes(tmp_path: Path) -> None:
    plain = CONCEPT.replace("about a", "fails since #12")
    root = _bundle(tmp_path, a=plain)
    assert "quote `description`" in knowledge_base.problems(root)[0]

    quoted = CONCEPT.replace("about a", '"fails since #12"')
    (root / "a.md").write_text(quoted, encoding="utf-8")
    knowledge_base.fix(root)
    text = (root / "index.md").read_text(encoding="utf-8")
    assert "- [A](a.md): fails since #12\n" in text


def test_value_that_is_only_a_comment_fails(tmp_path: Path) -> None:
    text = "---\ntype: # a\ntitle: #1 b\ndescription: #12 explains this\n---\n"
    root = _bundle(tmp_path, a=text)
    assert [line.split(": ")[1] for line in knowledge_base.problems(root)] == [
        "quote `type`",
        "quote `title`",
        "quote `description`",
    ]


def test_escapes_in_quoted_values_fail(tmp_path: Path) -> None:
    for value in ("'It''s cached'", '"a \\"b\\" c"', "'open", '"a" b'):
        root = _bundle(tmp_path, a=CONCEPT.replace("about a", value))
        assert "cannot read the quotes" in knowledge_base.problems(root)[0], value
    for value in ("It's cached", '"It\'s #12"', "'say \"hi\"'"):
        root = _bundle(tmp_path, a=CONCEPT.replace("about a", value))
        knowledge_base.fix(root)
        assert knowledge_base.problems(root) == [], value
