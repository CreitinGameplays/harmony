# Harmony vs. Rust

Build Harmony with `make`, install `rustc`, then run:

```sh
python3 benchmarks/compare.py
```

Both programs count primes through 2,000,000 with the same single-threaded
trial-division algorithm and `u64` arithmetic. Both use optimization level 2
and checked integer arithmetic. The input is passed at runtime, and every run
must produce exactly `148933`.

Compile timing includes compiler startup, code generation, and linking a fresh
executable. It excludes building the compilers and installing tools. Runtime
timing launches the executables directly, including process startup and output.
The harness warms up both languages, alternates their order, and prints the
median and range for each phase. Run on an idle machine for repeatable results.

This is one small compute-heavy workload, not a language-wide performance
ranking. The compilers use their own default target, runtime, and linking
pipeline; the test compares those end-to-end configurations rather than
isolating LLVM. Use `--samples`, `--harmony`, or `--rustc` to select sample
count or compiler binaries.
