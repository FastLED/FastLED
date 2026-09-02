#!/usr/bin/env python3
"""One command: measure an MP3 decoder change on host and hardware.

The workflow this replaces was six manual compiler invocations for the host
profile plus a device run whose single number carried no variance estimate. Both
halves are needed and neither is sufficient: on this decoder the host and the
ESP32-C6 have disagreed by 2.5x, and a change that removed 15 of 25 riscv32
instructions delivered 4.6% on device because the branches it removed were
predictable.

    uv run python ci/codec_cpu/report.py --baseline HEAD

runs both, prints one report, and says explicitly when a delta is inside the
run-to-run spread rather than letting it read as a result.
"""

from __future__ import annotations

import argparse
import subprocess
import sys
import time
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
HERE = Path(__file__).resolve().parent


def _run(command: list[str], label: str) -> tuple[int, str]:
    print(f"\n{'=' * 68}\n{label}\n{'=' * 68}", flush=True)
    started = time.monotonic()
    proc = subprocess.run(command, cwd=ROOT, capture_output=True, text=True)
    out = proc.stdout + proc.stderr
    # The toolchain shim prints an unavoidable libxml2 soname warning on this
    # host; it is noise, not a finding.
    for line in out.splitlines():
        if "libxml2" in line or "no version information" in line:
            continue
        print(line)
    print(f"  [{label.lower()} took {time.monotonic() - started:.0f}s, "
          f"rc={proc.returncode}]")
    return proc.returncode, out


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--baseline",
        default="HEAD",
        help="git ref to compare against; HEAD measures uncommitted work",
    )
    parser.add_argument("--board", default="esp32c6")
    parser.add_argument("--runs", type=int, default=2,
                        help="device repeats; 1 gives no variance estimate")
    parser.add_argument("--skip-host", action="store_true")
    parser.add_argument("--skip-device", action="store_true")
    parser.add_argument("--gates", action="store_true",
                        help="also run PSNR, conformance, sanitizers and lint")
    args = parser.parse_args(argv)

    failures: list[str] = []

    if not args.skip_host:
        rc, _ = _run(
            [sys.executable, str(HERE / "callgrind.py"),
             "--baseline", args.baseline],
            "HOST -- Callgrind, scalar, deterministic",
        )
        if rc:
            failures.append("host profile")

    if not args.skip_device:
        rc, _ = _run(
            [sys.executable, str(HERE / "device_profile.py"),
             "--board", args.board, "--runs", str(args.runs)],
            f"DEVICE -- {args.board}, {args.runs} run(s), the authority",
        )
        if rc:
            failures.append("device profile")

    if args.gates:
        conformance = ROOT / "ci" / "codec_conformance" / "run.py"
        for label, command in (
            ("conformance, fixed", [sys.executable, str(conformance)]),
            ("conformance, float", [sys.executable, str(conformance), "--float"]),
            ("sanitizers", [sys.executable, str(conformance), "--sanitize"]),
            ("lint", ["bash", "lint", "--cpp"]),
        ):
            rc, _ = _run(command, f"GATE -- {label}")
            if rc:
                failures.append(label)

    print(f"\n{'=' * 68}")
    if failures:
        print(f"FAILED: {', '.join(failures)}")
        return 1
    print("All requested measurements completed.")
    print("Reminder: quote the DEVICE ratio for speed claims. Host and device")
    print("have disagreed by 2.5x on this decoder, and static instruction")
    print("counts bound a win rather than measuring it.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
