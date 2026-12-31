#!/usr/bin/env python3
"""End-to-end compile and runtime comparison for matching executables."""

import argparse
from pathlib import Path
import platform
import shutil
from statistics import median
import subprocess
import tempfile
from time import perf_counter_ns


ROOT = Path(__file__).resolve().parents[1]
WORKLOAD = ROOT / "benchmarks" / "prime_count"
# pi(2,000,000), independently verified with a sieve of Eratosthenes.
INPUT = "x" * 20
EXPECTED = b"148933\n"


def run(command):
    start = perf_counter_ns()
    result = subprocess.run(
        command, cwd=ROOT, stdout=subprocess.PIPE, check=True, timeout=120
    )
    return (perf_counter_ns() - start) / 1_000_000, result.stdout


def measure(commands, samples, *, outputs=None, expected=None):
    times = {name: [] for name in commands}
    names = list(commands)
    # One warmup per language; reverse order every other round to limit drift.
    for round_no in range(samples + 1):
        for name in names if round_no % 2 == 0 else reversed(names):
            if outputs is not None:
                outputs[name].unlink(missing_ok=True)
            elapsed, stdout = run(commands[name])
            if expected is not None and stdout != expected:
                raise ValueError(f"{name}: expected {expected!r}, got {stdout!r}")
            if round_no:
                times[name].append(elapsed)
    return times


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--samples", type=int, default=7)
    parser.add_argument("--harmony", default=str(ROOT / "build" / "harmony"))
    parser.add_argument("--rustc", default="rustc")
    args = parser.parse_args()
    if args.samples < 2:
        parser.error("--samples must be at least 2")

    compilers = {}
    for name, requested in [("Harmony", args.harmony), ("Rust", args.rustc)]:
        executable = shutil.which(requested)
        if executable is None:
            parser.error(f"cannot find {requested}; build Harmony with `make` and install rustc")
        compilers[name] = Path(executable).absolute()

    print(platform.platform(), flush=True)
    for name, compiler in compilers.items():
        print(f"{name}: {run([compiler, '--version'])[1].decode().strip()}", flush=True)

    with tempfile.TemporaryDirectory(prefix="harmony-bench-") as tmp:
        outputs = {name: Path(tmp) / name.lower() for name in compilers}
        compile_commands = {
            "Harmony": [compilers["Harmony"], "build", "-O2",
                        WORKLOAD.with_suffix(".harmony"), "-o", outputs["Harmony"]],
            "Rust": [compilers["Rust"], "--edition=2021", "-C", "opt-level=2",
                     "-C", "overflow-checks=yes", "-C", "codegen-units=1",
                     WORKLOAD.with_suffix(".rs"), "-o", outputs["Rust"]],
        }
        compile_times = measure(compile_commands, args.samples, outputs=outputs)
        runtime_times = measure(
            {name: [binary, INPUT] for name, binary in outputs.items()},
            args.samples, expected=EXPECTED,
        )

    print(f"\nPrime counting through 2,000,000; {args.samples} samples per language")
    print(f"{'Phase':<10} {'Language':<10} {'Median ms':>10} {'Min ms':>10} {'Max ms':>10}")
    for phase, times in [("Compile", compile_times), ("Runtime", runtime_times)]:
        for name, values in times.items():
            print(f"{phase:<10} {name:<10} {median(values):10.2f}"
                  f" {min(values):10.2f} {max(values):10.2f}")


if __name__ == "__main__":
    main()
