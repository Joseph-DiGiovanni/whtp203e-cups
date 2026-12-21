#!/usr/bin/env python3
"""Test printer status reporting against an emulated CUPS backend and printer.

The filter gets the CUPS side channel on fd 4 (answering CUPS_SC_CMD_GET_BIDI) and the
back channel on fd 3. A thread watches the filter's output and answers each ~HS query
with a scripted reply, the way the WHTP203e firmware does.
"""
import argparse
import os
import socket
import subprocess
import sys
import threading
import time
from pathlib import Path

CUPS_SC_CMD_GET_BIDI = 3
CUPS_SC_STATUS_OK = 1
QUERY = b"~HS\r\n"
REASONS = ["media-empty-error", "cover-open-error", "marker-supply-empty-error"]


def hs_reply(paper_out=0, head_up=0, ribbon_out=0):
    """~HS reply in the format the printer sends (captured from a WHTP203e)."""
    return (
        b"\x02150,%d,0,1219,000,0,0,0,000,0,0,0\x03\r\n" % paper_out
        + b"\x02000,0,%d,%d,0,2,0,0,00000000,1,000\x03\r\n" % (head_up, ribbon_out)
        + b"\x028888,0\x03\r\n"
    )


def run(filt, ppd, raster, side_channel, replies, chunked=False):
    """side_channel: None (no fd 4), True/False (bidi supported). replies: one per ~HS, None = silent."""
    bc_r, bc_w = os.pipe()
    sc_ours, sc_theirs = socket.socketpair() if side_channel is not None else (None, None)

    def child_fds():
        os.dup2(bc_r, 3)
        if sc_theirs is not None:
            os.dup2(sc_theirs.fileno(), 4)

    env = dict(os.environ, PPD=ppd)
    proc = subprocess.Popen(
        [filt, "1", "user", "title", "1", "", raster],
        stdout=subprocess.PIPE, stderr=subprocess.PIPE, env=env,
        # Popen closes descriptors after preexec_fn runs; keep the dup2'd 3 and 4.
        preexec_fn=child_fds, pass_fds=[3, 4] if sc_theirs is not None else [3],
    )
    os.close(bc_r)
    if sc_theirs is not None:
        sc_theirs.close()

        def side():
            req = sc_ours.recv(64)
            if req[:1] == bytes([CUPS_SC_CMD_GET_BIDI]):
                sc_ours.sendall(bytes([CUPS_SC_CMD_GET_BIDI, CUPS_SC_STATUS_OK, 0, 1, 1 if side_channel else 0]))

        threading.Thread(target=side, daemon=True).start()

    out = bytearray()
    answered = 0
    while chunk := proc.stdout.read1(65536):
        out += chunk
        while out.count(QUERY) > answered:
            reply = replies[answered] if answered < len(replies) else None
            answered += 1
            if reply is None:
                continue
            try:
                if chunked:
                    for i in range(0, len(reply), 7):
                        os.write(bc_w, reply[i:i + 7])
                        time.sleep(0.01)
                else:
                    os.write(bc_w, reply)
            except BrokenPipeError:
                pass  # the filter stops reading after string 2 and may already have exited
    stderr = proc.stderr.read().decode(errors="replace")
    proc.wait()
    os.close(bc_w)
    if sc_ours is not None:
        sc_ours.close()
    return bytes(out), stderr, proc.returncode


def state_lines(stderr):
    return [line for line in stderr.splitlines() if line.startswith("STATE:")]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--filter", default="./rastertowhtspl")
    ap.add_argument("--ppd", default="ppd/Westinghouse-WHTP203e.ppd")
    ap.add_argument("--vectors", default="tests/vectors")
    args = ap.parse_args()

    vec = Path(args.vectors)
    raster = str(vec / "width_not_multiple_of_8.ras")
    job = (vec / "width_not_multiple_of_8.out").read_bytes()
    ppd = str(Path(args.ppd).resolve())
    all_clear = [f"STATE: -{','.join(REASONS)}"]

    cases = [
        ("no side channel", None, [], False, job, []),
        ("unidirectional backend", False, [], False, job, []),
        ("printer ready", True, [hs_reply(), hs_reply()], False, QUERY + job + QUERY, all_clear * 2),
        ("head open, then out of labels", True, [hs_reply(head_up=1), hs_reply(paper_out=1)], False,
         QUERY + job + QUERY,
         ["STATE: +cover-open-error", "STATE: -media-empty-error,marker-supply-empty-error",
          "STATE: +media-empty-error", "STATE: -cover-open-error,marker-supply-empty-error"]),
        ("ribbon out", True, [hs_reply(ribbon_out=1), hs_reply()], False, QUERY + job + QUERY,
         ["STATE: +marker-supply-empty-error", "STATE: -media-empty-error,cover-open-error"] + all_clear),
        ("reply split across reads", True, [hs_reply(head_up=1), hs_reply()], True, QUERY + job + QUERY,
         ["STATE: +cover-open-error", "STATE: -media-empty-error,marker-supply-empty-error"] + all_clear),
        ("printer silent", True, [None, None], False, QUERY + job + QUERY, []),
    ]

    failed = 0
    for name, side_channel, replies, chunked, want_out, want_state in cases:
        start = time.monotonic()
        out, stderr, rc = run(args.filter, ppd, raster, side_channel, replies, chunked)
        took = time.monotonic() - start
        problems = []
        if rc != 0:
            problems.append(f"exit {rc}")
        if out != want_out:
            problems.append(f"stdout differs (got {len(out)} bytes, expected {len(want_out)})")
        if state_lines(stderr) != want_state:
            problems.append(f"STATE lines {state_lines(stderr)}, expected {want_state}")
        if side_channel is not True and took > 1.5:
            problems.append(f"took {took:.1f}s without a bidirectional backend")
        if problems:
            failed += 1
            print(f"FAIL {name}: " + "; ".join(problems))
        else:
            print(f"ok   {name} ({took:.1f}s)")
    print(f"\n{len(cases) - failed}/{len(cases)} status cases passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
