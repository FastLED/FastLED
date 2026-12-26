"""ci/sync_wasm_frontend.py: comparing and mirroring the two copies of the WASM frontend."""

from pathlib import Path

import pytest

from ci import sync_wasm_frontend as sync


def _write(root: Path, relative: str, text: str) -> None:
    path = root / relative
    path.parent.mkdir(parents=True, exist_ok=True)
    _ = path.write_text(text, encoding="utf-8")


def _tree(root: Path) -> dict[str, str]:
    return {
        p.relative_to(root).as_posix(): p.read_text(encoding="utf-8")
        for p in sorted(root.rglob("*"))
        if p.is_file()
    }


@pytest.fixture
def frontends(tmp_path: Path) -> tuple[Path, Path]:
    fastled = tmp_path / "fastled"
    cli = tmp_path / "cli" / sync.CLI_FRONTEND_SUBDIR
    for root in (fastled, cli):
        _write(root, "src/ui/App.tsx", "app")
        _write(root, "src/engine/runtime.ts", "runtime")
        _write(root, "modules/core/worker.ts", "worker")
        _write(root, "tsconfig.json", "{}")
    # Each repository's own: never compared, never copied, never deleted.
    _write(fastled, "package.json", "fastled package")
    _write(fastled, "vendor/three/three.module.js", "fastled three")
    _write(fastled, "src/node_modules/x/index.js", "installed")
    _write(cli, "vendor/xterm/xterm.js", "cli xterm")
    _write(cli, "build_flags.toml", "cli flags")
    _write(cli, "app.ts", "cli entry, with the terminal")
    _write(fastled, "app.ts", "fastled entry")
    _write(cli, "modules/core/screenmap_sync.ts", "cli's old import path")
    return fastled, cli


def test_identical_frontends_have_no_drift(frontends: tuple[Path, Path]) -> None:
    fastled, cli = frontends
    drift = sync.compare(fastled, cli)
    assert drift.clean
    assert drift.count == 0


def test_compare_names_every_kind_of_drift(frontends: tuple[Path, Path]) -> None:
    fastled, cli = frontends
    _write(fastled, "src/engine/runtime.ts", "runtime v2")
    _write(fastled, "src/ui/BuildStatus.tsx", "new in fastled")
    _write(fastled, "types/three.d.ts", "new dir in fastled")
    _write(cli, "modules/core/dead.ts", "left behind in cli")
    _write(cli, "index.html", "only cli has it")

    drift = sync.compare(fastled, cli)
    assert drift.differs == ["src/engine/runtime.ts"]
    assert drift.only_in_source == ["src/ui/BuildStatus.tsx", "types/three.d.ts"]
    assert drift.only_in_destination == ["index.html", "modules/core/dead.ts"]
    assert drift.count == 5
    assert not drift.clean
    # Seen from the other side, the one-sided files swap.
    back = sync.compare(cli, fastled)
    assert back.differs == drift.differs
    assert back.only_in_source == drift.only_in_destination
    assert back.only_in_destination == drift.only_in_source


def test_mirror_makes_the_destination_match_and_leaves_the_rest(
    frontends: tuple[Path, Path],
) -> None:
    fastled, cli = frontends
    _write(fastled, "src/engine/runtime.ts", "runtime v2")
    _write(fastled, "src/ui/BuildStatus.tsx", "new in fastled")
    _write(cli, "modules/core/old/dead.ts", "left behind in cli")
    _write(cli, "index.html", "only cli has it")
    source_before = _tree(fastled)

    changed = sync.mirror(fastled, cli)
    assert changed.count == 4
    assert sync.compare(fastled, cli).clean
    assert _tree(fastled) == source_before  # the source is only read

    after = _tree(cli)
    assert after["src/engine/runtime.ts"] == "runtime v2"
    assert after["src/ui/BuildStatus.tsx"] == "new in fastled"
    assert "index.html" not in after
    assert "modules/core/old/dead.ts" not in after
    assert not (cli / "modules/core/old").exists()  # no empty directory left behind
    assert (cli / "modules/core").is_dir()
    # cli's own files are untouched, and FastLED's own were not copied over.
    assert after["vendor/xterm/xterm.js"] == "cli xterm"
    assert after["build_flags.toml"] == "cli flags"
    assert after["app.ts"] == "cli entry, with the terminal"
    assert after["modules/core/screenmap_sync.ts"] == "cli's old import path"
    assert "package.json" not in after
    assert "vendor/three/three.module.js" not in after
    assert "src/node_modules/x/index.js" not in after
    # A second run has nothing to do.
    assert sync.mirror(fastled, cli).clean


def test_command_line(
    frontends: tuple[Path, Path],
    monkeypatch: pytest.MonkeyPatch,
    capsys: pytest.CaptureFixture[str],
) -> None:
    fastled, cli = frontends
    cli_root = cli.parents[2]
    monkeypatch.setattr(sync, "FASTLED_FRONTEND", fastled)

    assert sync.main(["check", "--cli", str(cli_root)]) == 0
    assert "the same" in capsys.readouterr().out

    _write(fastled, "src/ui/App.tsx", "app v2")
    _write(cli, "src/ui/Old.tsx", "old")
    assert sync.main(["check", "--cli", str(cli_root)]) == 1
    out = capsys.readouterr().out
    assert "2 file(s)" in out
    assert "differs: src/ui/App.tsx" in out
    assert "only in cli: src/ui/Old.tsx" in out
    assert _tree(cli)["src/ui/App.tsx"] == "app"  # check changes nothing

    # The checkout can also come from the environment.
    monkeypatch.setenv(sync.CLI_ROOT_ENV, str(cli_root))
    assert sync.main(["push"]) == 0
    assert "copied 1, deleted 1" in capsys.readouterr().out
    assert sync.main(["check"]) == 0

    # pull copies the other way.
    _write(cli, "src/ui/App.tsx", "edited in cli")
    assert sync.main(["pull"]) == 0
    assert _tree(fastled)["src/ui/App.tsx"] == "edited in cli"


def test_a_missing_or_wrong_checkout_is_an_error(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.delenv(sync.CLI_ROOT_ENV, raising=False)
    with pytest.raises(SystemExit, match="No FastLED/cli checkout"):
        _ = sync.main(["check"])
    with pytest.raises(SystemExit, match="is not a directory"):
        _ = sync.main(["check", "--cli", str(tmp_path)])
