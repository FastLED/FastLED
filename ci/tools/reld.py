"""Provision reld, the single native linker for every host build (#4610 follow-up).

reld (https://github.com/zackees/reld) is FastLED's one host-native linker on
Linux, macOS and Windows. It links ELF natively and routes what its native
engine cannot honour -- ThinLTO/plugin links on Linux, and COFF/Mach-O until
its own backends land -- to an lld "bridge". FastLED pins that bridge to the
lld shipped with clang-tool-chain so a link never depends on whichever lld or
rust-lld happens to be on the machine.

``ensure_reld()`` downloads the pinned release once into ``.cached/reld``,
verifies its SHA-256 against the table below (copied from the release's
``SHA256SUMS``), and returns the executable. Other linkers are banned from the
host build surface by ``ci/lint/banned_linkers.py``.
"""

from __future__ import annotations

import hashlib
import os
import platform
import shutil
import tarfile
import tempfile
import time
import zipfile
from http.client import HTTPResponse
from pathlib import Path, PurePosixPath
from typing import cast
from urllib.request import urlopen


VERSION = "0.2.3"
# A stalled connection is dropped and tried again instead of holding up the
# build: one CI job spent 100 s here without a word (#4543).
STALL_TIMEOUT_SECONDS = 20
ATTEMPTS = 3
# reld v0.2.3 SHA256SUMS, one entry per supported host triple.
SHA256: dict[str, str] = {
    "x86_64-unknown-linux-gnu": "33927b4b243c418ce81094ccb0741ddd4d06cf77fc2b56d29d9cc8a6b8ff297d",
    "aarch64-unknown-linux-gnu": "45e89ee11e838f66f37cf6cd5fe35178d296219cd3a0d92172e1740cb75df3f1",
    "x86_64-apple-darwin": "073565e1fff66671ab27bbc83f4fe31b9dd6bcdc2163ce1e06b6eb5f7b185e8f",
    "aarch64-apple-darwin": "d688c529eda43a18bed4477d0aa5fb7bd1982caf84b2689e850e5f88317e20d8",
    "x86_64-pc-windows-msvc": "be053e50da77dfecd559d764bd4f3659da3e84a278b425849ee95c5de50f699f",
    "aarch64-pc-windows-msvc": "eba79aa6c769fd825f3f842838c88bcbb0bbf5b715c19a16b05c4bd377261a4d",
}

PROJECT_ROOT = Path(__file__).resolve().parents[2]
CACHE_ROOT = PROJECT_ROOT / ".cached" / "reld"

# The lld flavour reld bridges to, by host OS. FastLED's Windows host target
# is MinGW (x86_64-windows-gnu), which reld bridges through `ld.lld -m i386pep`.
_BRIDGE_TOOL = {"Linux": "ld.lld", "Darwin": "ld64.lld", "Windows": "ld.lld"}


def host_triple(system: str, machine: str) -> str:
    arch = {
        "x86_64": "x86_64",
        "amd64": "x86_64",
        "arm64": "aarch64",
        "aarch64": "aarch64",
    }.get(machine.lower())
    os_part = {
        "Linux": "unknown-linux-gnu",
        "Darwin": "apple-darwin",
        "Windows": "pc-windows-msvc",
    }.get(system)
    triple = f"{arch}-{os_part}"
    if arch is None or os_part is None or triple not in SHA256:
        raise RuntimeError(f"reld {VERSION} has no release for {system} {machine}")
    return triple


def archive_name(triple: str) -> str:
    suffix = ".zip" if "windows" in triple else ".tar.gz"
    return f"reld-v{VERSION}-{triple}{suffix}"


def safe_member(name: str, root: str) -> Path:
    """Reject archive paths that could escape the install directory."""
    path = PurePosixPath(name)
    if (
        not name
        or "\\" in name
        or path.is_absolute()
        or ".." in path.parts
        or path.parts[0] != root
        or ":" in name
    ):
        raise ValueError(f"Unsafe reld archive path: {name}")
    return Path(*path.parts)


def extract(archive: Path, destination: Path, root: str) -> None:
    """Extract a reld release archive (tar.gz or zip) with path checks."""
    if archive.suffix == ".zip":
        with zipfile.ZipFile(archive) as source:
            for info in source.infolist():
                relative = safe_member(info.filename.rstrip("/"), root)
                output = destination / relative
                if info.is_dir():
                    output.mkdir(parents=True, exist_ok=True)
                    continue
                output.parent.mkdir(parents=True, exist_ok=True)
                with source.open(info) as data, output.open("wb") as out:
                    shutil.copyfileobj(data, out)
        return
    with tarfile.open(archive, "r:gz") as source:
        for member in source:
            relative = safe_member(member.name.rstrip("/"), root)
            if not (member.isdir() or member.isfile()):
                raise ValueError(f"Archive special file is forbidden: {member.name}")
            output = destination / relative
            if member.isdir():
                output.mkdir(parents=True, exist_ok=True)
                continue
            output.parent.mkdir(parents=True, exist_ok=True)
            data = source.extractfile(member)
            if data is None:
                raise ValueError(f"Cannot read archive file: {member.name}")
            with data, output.open("wb") as out:
                shutil.copyfileobj(data, out)
            output.chmod(member.mode & 0o777)


def _sha256(path: Path) -> str:
    hasher = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            hasher.update(chunk)
    return hasher.hexdigest()


def _download(url: str, output: Path) -> None:
    """Fetch ``url`` and say how long it took."""
    print(f"[reld] Downloading {url}", flush=True)
    for attempt in range(1, ATTEMPTS + 1):
        start = time.monotonic()
        try:
            opened = cast(HTTPResponse, urlopen(url, timeout=STALL_TIMEOUT_SECONDS))
            with opened as response, output.open("wb") as out:
                shutil.copyfileobj(response, out)
        except OSError as error:
            elapsed = time.monotonic() - start
            print(f"[reld] Attempt {attempt} failed after {elapsed:.1f}s: {error}")
            if attempt == ATTEMPTS:
                raise
            continue
        size = output.stat().st_size / 1e6
        elapsed = time.monotonic() - start
        print(f"[reld] Downloaded {size:.1f} MB in {elapsed:.1f}s", flush=True)
        return


def executable_name(triple: str) -> str:
    return "reld.exe" if "windows" in triple else "reld"


def ensure_reld(cache_root: Path = CACHE_ROOT) -> Path:
    """Return the pinned reld executable, downloading and verifying it once."""
    triple = host_triple(platform.system(), platform.machine())
    root = f"reld-v{VERSION}-{triple}"
    install_dir = cache_root / root
    linker = install_dir / executable_name(triple)
    if linker.is_file():
        return linker
    cache_root.mkdir(parents=True, exist_ok=True)
    name = archive_name(triple)
    url = f"https://github.com/zackees/reld/releases/download/v{VERSION}/{name}"
    staging = Path(tempfile.mkdtemp(prefix=f".{root}-", dir=cache_root))
    try:
        archive = staging / name
        _download(url, archive)
        digest = _sha256(archive)
        if digest != SHA256[triple]:
            raise ValueError(f"SHA-256 mismatch for {name}: {digest}")
        extract(archive, staging, root)
        if not (staging / root / executable_name(triple)).is_file():
            raise FileNotFoundError(f"reld executable missing from {name}")
        try:
            # Atomic publish; a concurrent installer that won the race is fine.
            os.replace(staging / root, install_dir)
        except OSError:
            if not linker.is_file():
                raise
    finally:
        shutil.rmtree(staging, ignore_errors=True)
    return linker


def bridge_linker() -> Path:
    """The clang-tool-chain lld that reld delegates bridged links to.

    Required on every host: ThinLTO links on Linux and all COFF/Mach-O links
    on Windows/macOS go through the bridge, and without an explicit bridge
    reld would silently pick whatever rust-lld is on the machine. clang-tool-
    chain is a hard dependency of native builds, so a failed lookup is an
    error, not a fallback (CodeRabbit on #4632).
    """
    system = platform.system()
    tool = _BRIDGE_TOOL.get(system)
    if tool is None:
        raise RuntimeError(f"reld has no bridge linker mapping for host {system}")
    from clang_tool_chain.wrapper import (  # noqa: PLC0415 - heavy import, deferred
        find_tool_binary,
    )

    found = Path(find_tool_binary(tool))
    if not found.is_file():
        raise FileNotFoundError(
            f"reld bridge linker {tool} not found in clang-tool-chain ({found}); "
            "run ./install to provision the toolchain"
        )
    return found


def main() -> None:
    linker = ensure_reld()
    print(linker)
    print(f"bridge: {bridge_linker()}")


if __name__ == "__main__":
    main()
