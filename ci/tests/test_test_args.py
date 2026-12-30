import pytest

from ci.util import test_args
from ci.util.test_args import parse_args


@pytest.mark.parametrize(
    "target",
    ["color_profile_tiny_layout", "json_low_memory", "engine_worker_defaults_runtime"],
)
def test_isolated_query_bypasses_host_dll_smart_selection(target: str) -> None:
    parsed = parse_args(["--unit", target])
    assert parsed.test == target
    assert parsed.cpp
    assert parsed.unit


def test_debug_thin_shorthand_matches_named_build_mode(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(test_args.sys, "platform", "linux")
    shorthand = parse_args(["--unit", "--debug-thin"])
    named = parse_args(["--unit", "--build-mode", "debug-thin"])
    assert shorthand.build_mode == named.build_mode == "debug-thin"
    assert not shorthand.debug


@pytest.mark.parametrize("other", [["--debug"], ["--build-mode", "quick"]])
def test_debug_thin_rejects_conflicting_modes(
    monkeypatch: pytest.MonkeyPatch, other: list[str]
) -> None:
    monkeypatch.setattr(test_args.sys, "platform", "linux")
    with pytest.raises(SystemExit):
        parse_args(["--debug-thin", *other])


def test_named_debug_thin_rejects_full_debug(
    monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    monkeypatch.setattr(test_args.sys, "platform", "linux")
    with pytest.raises(SystemExit):
        parse_args(["--debug", "--build-mode", "debug-thin"])
    assert "cannot be combined with --debug" in capsys.readouterr().err


def test_debug_thin_is_explained_in_help(capsys: pytest.CaptureFixture[str]) -> None:
    with pytest.raises(SystemExit) as exc:
        parse_args(["--help"])
    assert exc.value.code == 0
    assert "--debug-thin" in capsys.readouterr().out


@pytest.mark.parametrize("mode", ["--debug-thin", "--build-mode"])
def test_debug_thin_rejects_other_hosts(
    monkeypatch: pytest.MonkeyPatch, mode: str
) -> None:
    monkeypatch.setattr(test_args.sys, "platform", "darwin")
    argv = ["--unit", mode]
    if mode == "--build-mode":
        argv.append("debug-thin")
    with pytest.raises(SystemExit):
        parse_args(argv)


def test_debug_thin_rejects_emulator_runs(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(test_args.sys, "platform", "linux")
    with pytest.raises(SystemExit):
        parse_args(["--debug-thin", "--run", "uno"])
