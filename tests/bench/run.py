#!/usr/bin/env python3
"""Benchmark baseline C+.

Pemakaian:
    python3 tests/bench/run.py ./cplus [--runs 5] [--warmup 1]
    python3 tests/bench/run.py ./cplus --interp-arg --vm --only fib --only closure

Setiap kasus dijalankan sebagai proses terpisah dan diukur wall time (ns)
serta max RSS (KB) lewat os.wait4, bukan time shell, agar hasil stabil.
"""

import argparse
import os
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BENCH_DIR = Path(__file__).resolve().parent


def run_once(interp, case, interp_args):
    stderr = tempfile.TemporaryFile()
    try:
        start = time.perf_counter_ns()
        proc = subprocess.Popen(
            [interp, *interp_args, str(BENCH_DIR / case)],
            cwd=ROOT,
            stdout=subprocess.DEVNULL,
            stderr=stderr,
        )
        _, status, usage = os.wait4(proc.pid, 0)
        elapsed = time.perf_counter_ns() - start
        code = os.waitstatus_to_exitcode(status)
        proc.returncode = code
        if code != 0:
            stderr.seek(0)
            err = stderr.read().decode("utf-8", "replace").strip()
            raise RuntimeError(f"{case} exited {code}: {err}")
        return elapsed, usage.ru_maxrss
    finally:
        stderr.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("interp", help="path ke binary cplus")
    parser.add_argument("--runs", type=int, default=5)
    parser.add_argument("--warmup", type=int, default=1)
    parser.add_argument("--interp-arg", action="append", default=[])
    parser.add_argument("--vm", action="store_true",
                        help="jalankan dengan backend bytecode eksperimen (--vm)")
    parser.add_argument("--skip", action="append", default=[],
                        help="lewati kasus benchmark (nama tanpa .cp)")
    parser.add_argument("--only", action="append", default=[])
    args = parser.parse_args()

    interp = os.path.abspath(args.interp)
    if args.vm:
        args.interp_arg.append("--vm")
    cases = sorted(p.name for p in BENCH_DIR.glob("*.cp"))
    if args.only:
        wanted = set(args.only)
        cases = [c for c in cases if c.removesuffix(".cp") in wanted]
    if args.skip:
        skipped = set(args.skip)
        cases = [c for c in cases if c.removesuffix(".cp") not in skipped]
    if not cases:
        print("tidak ada benchmark", file=sys.stderr)
        return 2

    print(f"interpreter: {interp} {' '.join(args.interp_arg)}")
    print(f"{'case':<16} {'min(ms)':>10} {'median(ms)':>10} {'max(ms)':>10} {'rss(KB)':>10}")
    for case in cases:
        for _ in range(args.warmup):
            run_once(interp, case, args.interp_arg)
        samples = []
        rss = 0
        for _ in range(args.runs):
            elapsed, maxrss = run_once(interp, case, args.interp_arg)
            samples.append(elapsed / 1_000_000.0)
            rss = max(rss, maxrss)
        print(
            f"{case.removesuffix('.cp'):<16} "
            f"{min(samples):>10.2f} {statistics.median(samples):>10.2f} "
            f"{max(samples):>10.2f} {rss:>10d}"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
