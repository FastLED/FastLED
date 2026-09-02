#!/usr/bin/env python3
"""Time the MP3 decoder on attached hardware, with a variance estimate.

`bash autoresearch <board> --mp3` reports one number. One number is not a
measurement: this project has already published two speed figures that were
wrong, one of them because a single run landed on a loaded machine. Repeating
the run and reporting the spread is what makes a small delta trustworthy -- the
last accepted change was 4.6%, which a single pair of runs cannot distinguish
from noise without knowing the noise.

Also handles two local mechanics that otherwise waste a cycle each time:
a stale fbuild daemon (which fails with a misleading "port is busy" that is
really EACCES) and the dialout group.
"""

from __future__ import annotations

import argparse
import json
import re
import statistics
import subprocess
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]

# "Layer III only -- minimp3 46512 us, helix 35084 us  ->  minimp3-fixed is 1.33x helix"
RE_L3 = re.compile(
    r"Layer III only -- minimp3 (\d+) us, helix (\d+) us.*?is ([\d.]+)x helix"
)
RE_DECODE = re.compile(r"decode (\d+) us for (\d+) us of audio -> ([\d.]+)x real time")
RE_SUPPRESSED = re.compile(r"not the same work, ratio suppressed")
RE_PASS = re.compile(r"MP3 CODEC TEST PASSED")
RE_FNV = re.compile(r"combined_fnv1a=0x([0-9a-f]+)")


def _kill_stale_daemon() -> None:
    """A daemon started before the dialout group was granted cannot open the
    port, and reports it as "port is busy or doesn't exist" -- which sends you
    looking for a stuck process rather than at credentials."""
    found = subprocess.run(
        ["pgrep", "-x", "fbuild-daemon"], capture_output=True, text=True
    )
    for pid in found.stdout.split():
        subprocess.run(["kill", pid], capture_output=True)


def run_once(board: str, timeout: int) -> dict[str, object] | None:
    _kill_stale_daemon()
    inner = (
        "source /home/niteris/.clud/tmp/nixcompat/env.sh 2>/dev/null; "
        f"bash autoresearch {board} --mp3 --skip-lint"
    )
    proc = subprocess.run(
        ["sg", "dialout", "-c", f"bash -c '{inner}'"],
        cwd=ROOT, capture_output=True, text=True, timeout=timeout,
    )
    out = proc.stdout + proc.stderr
    if RE_SUPPRESSED.search(out):
        print("  ratio suppressed: the two decoders did not decode the same "
              "work. Refusing to report a number.", file=sys.stderr)
        return None
    if not RE_PASS.search(out):
        tail = "\n".join(out.strip().splitlines()[-6:])
        print(f"  run did not pass:\n{tail}", file=sys.stderr)
        return None
    l3, dec, fnv = RE_L3.search(out), RE_DECODE.search(out), RE_FNV.search(out)
    if not (l3 and dec):
        print("  could not parse the result line", file=sys.stderr)
        return None
    return {
        "l3_us": int(l3.group(1)),
        "helix_us": int(l3.group(2)),
        "ratio": float(l3.group(3)),
        "decode_us": int(dec.group(1)),
        "audio_us": int(dec.group(2)),
        "realtime": float(dec.group(3)),
        "fnv1a": fnv.group(1) if fnv else None,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--board", default="esp32c6")
    parser.add_argument("--runs", type=int, default=2,
                        help="repeat count; 1 gives no variance estimate")
    parser.add_argument("--timeout", type=int, default=1500)
    parser.add_argument("--json", type=Path, help="write the raw results here")
    args = parser.parse_args(argv)

    results: list[dict[str, object]] = []
    for i in range(args.runs):
        print(f"  run {i + 1}/{args.runs} on {args.board}...", flush=True)
        got = run_once(args.board, args.timeout)
        if got is None:
            return 1
        results.append(got)
        print(f"    L3 {got['l3_us']} us  helix {got['helix_us']} us  "
              f"{got['ratio']}x  {got['realtime']}x real time")

    checksums = {r["fnv1a"] for r in results}
    if len(checksums) > 1:
        # Output changing between runs of the same build is not noise.
        print(f"  CHECKSUMS DIFFER between runs: {checksums}", file=sys.stderr)
        return 1

    l3 = [int(r["l3_us"]) for r in results]
    helix = [int(r["helix_us"]) for r in results]
    ratios = [float(r["ratio"]) for r in results]
    spread = (max(l3) - min(l3)) / min(l3) * 100 if min(l3) else 0.0

    print()
    print(f"  minimp3 L3   median {statistics.median(l3):>10,.0f} us   "
          f"spread {spread:.2f}%")
    print(f"  helix L3     median {statistics.median(helix):>10,.0f} us")
    print(f"  ratio        median {statistics.median(ratios):.3f}x helix")
    print(f"  checksum     0x{results[0]['fnv1a']}")
    if args.runs > 1 and spread > 2.0:
        print(f"  NOTE: {spread:.1f}% spread across runs -- treat deltas "
              f"smaller than that as unresolved.")

    if args.json:
        args.json.write_text(json.dumps(results, indent=2))
        print(f"  wrote {args.json}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
