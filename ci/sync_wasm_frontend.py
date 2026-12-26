"""Keep the WASM viewer frontend in FastLED and in FastLED/cli the same.

The React frontend lives twice: here, in ``src/platforms/wasm/compiler``, and
in FastLED/cli as ``src/fastled/frontend``. Both must have the same source,
or a fix made in one repository is missing from the other.

    uv run python ci/sync_wasm_frontend.py check --cli ../cli
    uv run python ci/sync_wasm_frontend.py push  --cli ../cli   # FastLED -> cli
    uv run python ci/sync_wasm_frontend.py pull  --cli ../cli   # cli -> FastLED

``check`` lists every file that differs and exits 1 if there is one, so it
can gate a release. ``push`` and ``pull`` make the destination match the
source exactly, which includes deleting files the source does not have.

Only the frontend's own source is compared (``SYNCED_DIRS`` and
``SYNCED_FILES``). Each repository keeps its own vendored libraries, package
manifest and toolchain inputs, and the few files in ``HOST_OWNED``: the entry
points, where cli adds its terminal.
"""

import argparse
import hashlib
import os
import shutil
import sys
from dataclasses import dataclass, field
from pathlib import Path


PROJECT_ROOT = Path(__file__).resolve().parent.parent
FASTLED_FRONTEND = PROJECT_ROOT / "src" / "platforms" / "wasm" / "compiler"
CLI_FRONTEND_SUBDIR = Path("src") / "fastled" / "frontend"
CLI_ROOT_ENV = "FASTLED_CLI_ROOT"

# Compared recursively.
SYNCED_DIRS: tuple[str, ...] = ("src", "types", "modules")
# Compared one by one, when either side has them.
SYNCED_FILES: tuple[str, ...] = (
    "index.html",
    "types.d.ts",
    "emscripten.d.ts",
    "tsconfig.json",
)
# Inside a synced directory, but each repository's own: never compared,
# copied or deleted. (``app.ts`` and ``index.css``, the entry points that
# differ by cli's xterm imports, are simply not in ``SYNCED_FILES``.)
HOST_OWNED: frozenset[str] = frozenset(
    {
        # cli's re-export of src/engine/screenmapSync.ts under its old path.
        "modules/core/screenmap_sync.ts",
    }
)
# Never source: build output and editor or OS droppings.
IGNORED_NAMES: frozenset[str] = frozenset(
    {"node_modules", "dist", "__pycache__", ".DS_Store"}
)


@dataclass(frozen=True)
class Drift:
    """Files that keep two frontend trees from being the same, as relative POSIX paths."""

    differs: list[str] = field(default_factory=lambda: list[str]())
    only_in_source: list[str] = field(default_factory=lambda: list[str]())
    only_in_destination: list[str] = field(default_factory=lambda: list[str]())

    @property
    def clean(self) -> bool:
        return not (self.differs or self.only_in_source or self.only_in_destination)

    @property
    def count(self) -> int:
        return (
            len(self.differs) + len(self.only_in_source) + len(self.only_in_destination)
        )


def _digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def synced_files(root: Path) -> dict[str, Path]:
    """The files under ``root`` that take part in the comparison, by relative POSIX path."""
    found: dict[str, Path] = {}
    for name in SYNCED_DIRS:
        base = root / name
        if not base.is_dir():
            continue
        for directory, subdirs, files in os.walk(base):
            subdirs[:] = sorted(d for d in subdirs if d not in IGNORED_NAMES)
            for file in files:
                if file in IGNORED_NAMES:
                    continue
                path = Path(directory) / file
                relative = path.relative_to(root).as_posix()
                if relative not in HOST_OWNED:
                    found[relative] = path
    for name in SYNCED_FILES:
        path = root / name
        if path.is_file():
            found[name] = path
    return found


def compare(source: Path, destination: Path) -> Drift:
    """What would have to change in ``destination`` for it to match ``source``."""
    ours = synced_files(source)
    theirs = synced_files(destination)
    drift = Drift()
    for relative in sorted(ours.keys() | theirs.keys()):
        if relative not in theirs:
            drift.only_in_source.append(relative)
        elif relative not in ours:
            drift.only_in_destination.append(relative)
        elif _digest(ours[relative]) != _digest(theirs[relative]):
            drift.differs.append(relative)
    return drift


def mirror(source: Path, destination: Path) -> Drift:
    """Make ``destination`` match ``source``. Returns what was changed."""
    drift = compare(source, destination)
    for relative in [*drift.differs, *drift.only_in_source]:
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        _ = shutil.copyfile(source / relative, target)
    for relative in drift.only_in_destination:
        target = destination / relative
        target.unlink()
        # Leave no empty directory behind, but never remove a synced root.
        parent = target.parent
        while (
            parent != destination
            and parent.parent != destination
            and not any(parent.iterdir())
        ):
            parent.rmdir()
            parent = parent.parent
    return drift


def resolve_cli_frontend(cli_root: str | None) -> Path:
    """The frontend directory of a FastLED/cli checkout, from ``--cli`` or the environment."""
    raw = cli_root or os.environ.get(CLI_ROOT_ENV)
    if not raw:
        raise SystemExit(
            f"No FastLED/cli checkout given. Pass --cli <path> or set {CLI_ROOT_ENV}."
        )
    root = Path(raw).expanduser().resolve()
    frontend = root / CLI_FRONTEND_SUBDIR
    if not frontend.is_dir():
        raise SystemExit(
            f"{frontend} is not a directory; is {root} a FastLED/cli checkout?"
        )
    return frontend


def _report(drift: Drift, source_name: str, destination_name: str) -> None:
    for title, paths in (
        ("differs", drift.differs),
        (f"only in {source_name}", drift.only_in_source),
        (f"only in {destination_name}", drift.only_in_destination),
    ):
        for relative in paths:
            print(f"  {title}: {relative}")


class _Args(argparse.Namespace):
    command: str = "check"
    cli: str | None = None


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    _ = parser.add_argument(
        "command",
        choices=("check", "push", "pull"),
        help="check: report drift; push: FastLED -> cli; pull: cli -> FastLED",
    )
    _ = parser.add_argument(
        "--cli", help=f"path of the FastLED/cli checkout (default: ${CLI_ROOT_ENV})"
    )
    args = parser.parse_args(argv, namespace=_Args())
    cli_frontend = resolve_cli_frontend(args.cli)

    if args.command == "check":
        drift = compare(FASTLED_FRONTEND, cli_frontend)
        if drift.clean:
            print("The frontend is the same in FastLED and FastLED/cli.")
            return 0
        print(f"{drift.count} file(s) keep the two frontends apart:")
        _report(drift, "FastLED", "cli")
        print(
            "Run `push` to copy FastLED's frontend to cli, or `pull` for the other way."
        )
        return 1

    if args.command == "push":
        source, destination, names = FASTLED_FRONTEND, cli_frontend, ("FastLED", "cli")
    else:
        source, destination, names = cli_frontend, FASTLED_FRONTEND, ("cli", "FastLED")
    drift = mirror(source, destination)
    if drift.clean:
        print(f"{names[1]} already matches {names[0]}; nothing was changed.")
        return 0
    print(f"Made {names[1]} match {names[0]}:")
    print(
        f"  copied {len(drift.differs) + len(drift.only_in_source)}, deleted {len(drift.only_in_destination)}"
    )
    _report(drift, names[0], names[1])
    return 0


if __name__ == "__main__":
    sys.exit(main())
