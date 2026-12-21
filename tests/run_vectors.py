#!/usr/bin/env python3
"""Run the recorded acceptance vectors (docs/SPEC.md section 9) against the filter."""
import argparse
import json
import os
import subprocess
import sys
from pathlib import Path


def first_diff(a: bytes, b: bytes) -> int:
    n = min(len(a), len(b))
    for i in range(n):
        if a[i] != b[i]:
            return i
    return n


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--filter", default="./rastertowhtspl")
    ap.add_argument("--ppd", default="ppd/Westinghouse-WHTP203e.ppd")
    ap.add_argument("--vectors", default="tests/vectors")
    args = ap.parse_args()

    vec = Path(args.vectors)
    cases = json.loads((vec / "manifest.json").read_text())
    ppd = str(Path(args.ppd).resolve())
    failed = 0
    for case in cases:
        name = case["name"]
        env = dict(os.environ)
        env.pop("PPD", None)
        if case["use_ppd"]:
            env["PPD"] = ppd
        proc = subprocess.run(
            [args.filter, "1", "user", "title", "1", case["options"], str(vec / f"{name}.ras")],
            env=env, capture_output=True,
        )
        expected = (vec / f"{name}.out").read_bytes()
        problems = []
        if proc.returncode != case["expected_exit"]:
            problems.append(f"exit {proc.returncode}, expected {case['expected_exit']}")
        if proc.stdout != expected:
            off = first_diff(proc.stdout, expected)
            lo = max(0, off - 16)
            problems.append(
                f"stdout differs at offset {off} (got {len(proc.stdout)} bytes, expected {len(expected)})\n"
                f"      got:      {proc.stdout[lo:off + 16]!r}\n"
                f"      expected: {expected[lo:off + 16]!r}"
            )
        if problems:
            failed += 1
            print(f"FAIL {name}: " + "\n    ".join(problems))
            if proc.stderr:
                print("    stderr: " + proc.stderr.decode(errors="replace").strip())
        else:
            print(f"ok   {name}")
    print(f"\n{len(cases) - failed}/{len(cases)} vectors passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
