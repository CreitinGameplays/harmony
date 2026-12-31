#!/usr/bin/env bash
# harmony-base LLVM backend tests (docs/harmony.md §19.4, §19.6 accept suite).
#
# Each case is a small .harmony program. It is compiled and run through the
# driver and its exit status is compared with the `// EXPECT: <n>` header.
# A case may also set `// EXPECT-TRAP: <code>` for a program that must trap
# (exit 70) instead. The generated IR must contain `// IR: <substr>` when
# given. All programs stay inside the M1 slice (scalars, functions, control
# flow, trapping arithmetic).
set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/tests/env.sh"
HB="$HARMONY"   # compiler under test (default: legacy; override with HARMONY=)
CASES="$ROOT/tests/harmony/codegen"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

pass=0
fail=0

run_case() {
    local src="$1"
    local name
    name="$(basename "$src" .harmony)"
    local expect trap irwant outwant flags
    local outb64 errb64
    expect="$(sed -n 's|^// EXPECT: *\([0-9]*\).*|\1|p' "$src" | head -1)"
    trap="$(sed -n 's|^// EXPECT-TRAP: *\([A-Z0-9-]*\).*|\1|p' "$src" | head -1)"
    irwant="$(sed -n 's|^// IR: *||p' "$src" | head -1)"
    outwant="$(sed -n 's|^// EXPECT-OUT: *||p' "$src" | head -1)"
    flags="$(sed -n 's|^// FLAGS: *||p' "$src" | head -1)"
    outb64="$(sed -n 's|^// EXPECT-STDOUT-B64: *||p' "$src" | head -1)"
    errb64="$(sed -n 's|^// EXPECT-STDERR-B64: *||p' "$src" | head -1)"

    # shellcheck disable=SC2086
    "$HB" $flags run "$src" >"$TMP/out" 2>"$TMP/err"
    local rc=$?
    # A crash is a *signal* death, which the driver reports on stderr (it
    # keeps the shell's 128+n code). A large exit code alone is not a crash:
    # `run` forwards `main`'s value mod 256, so 241 is a legitimate result.
    if [ "$rc" -ge 128 ] && grep -q "killed by signal" "$TMP/err"; then
        fail=$((fail + 1)); printf 'FAIL %s (crashed, exit %s)\n' "$name" "$rc"; return
    fi
    if [ "$rc" -ge 128 ] && [ -z "$expect" ] && [ -z "$trap" ]; then
        fail=$((fail + 1)); printf 'FAIL %s (crashed, exit %s)\n' "$name" "$rc"; return
    fi
    if [ -n "$trap" ]; then
        if [ "$rc" = "70" ] && grep -q "$trap" "$TMP/err"; then
            pass=$((pass + 1)); printf 'ok   %s (trap %s)\n' "$name" "$trap"
        else
            fail=$((fail + 1)); printf 'FAIL %s (want trap %s exit 70, got exit %s)\n' "$name" "$trap" "$rc"
            sed 's/^/     /' "$TMP/err" | head -3
        fi
        return
    fi
    if [ "$rc" = "$expect" ]; then
        pass=$((pass + 1)); printf 'ok   %s (exit %s)\n' "$name" "$rc"
    else
        fail=$((fail + 1)); printf 'FAIL %s (want exit %s, got %s)\n' "$name" "$expect" "$rc"
        sed 's/^/     /' "$TMP/err" | head -3
    fi
    # A program may assert its stdout: every `// EXPECT-OUT: <line>` must
    # match a line in stdout.
    if [ -n "$outwant" ]; then
        local oline okall=1
        while IFS= read -r oline; do
            [ -z "$oline" ] && continue
            if ! grep -qF "$oline" "$TMP/out"; then
                okall=0
                fail=$((fail + 1)); printf 'FAIL %s (stdout lacks %s)\n' "$name" "$oline"
                sed 's/^/     /' "$TMP/out" | head -5
                break
            fi
        done <<EOF
$(sed -n 's|^// EXPECT-OUT: *||p' "$src")
EOF
        if [ "$okall" = "1" ]; then
            pass=$((pass + 1)); printf 'ok   %s (stdout matches)\n' "$name"
        fi
    fi
    if [ -n "$irwant" ]; then
        # shellcheck disable=SC2086
        "$HB" $flags emit-llvm "$src" >"$TMP/ir" 2>/dev/null
        if grep -q "$irwant" "$TMP/ir"; then
            pass=$((pass + 1)); printf 'ok   %s (ir contains %s)\n' "$name" "$irwant"
        else
            fail=$((fail + 1)); printf 'FAIL %s (ir lacks %s)\n' "$name" "$irwant"
        fi
    fi
    if [ -n "$outb64" ]; then
        local gotb64
        gotb64="$(base64 -w0 <"$TMP/out" 2>/dev/null || base64 <"$TMP/out" | tr -d '\n')"
        if [ "$gotb64" = "$outb64" ]; then
            pass=$((pass + 1)); printf 'ok   %s (stdout exact bytes)\n' "$name"
        else
            fail=$((fail + 1)); printf 'FAIL %s (stdout bytes %s != %s)\n' "$name" "$gotb64" "$outb64"
            od -An -tx1 "$TMP/out" | head -3 | sed 's/^/     /'
        fi
    fi
    if [ -n "$errb64" ]; then
        local goteb64
        goteb64="$(base64 -w0 <"$TMP/err" 2>/dev/null || base64 <"$TMP/err" | tr -d '\n')"
        if [ "$goteb64" = "$errb64" ]; then
            pass=$((pass + 1)); printf 'ok   %s (stderr exact bytes)\n' "$name"
        else
            fail=$((fail + 1)); printf 'FAIL %s (stderr bytes %s != %s)\n' "$name" "$goteb64" "$errb64"
            od -An -tx1 "$TMP/err" | head -3 | sed 's/^/     /'
        fi
    fi
}

shopt -s nullglob
for src in "$CASES"/*.harmony; do
    run_case "$src"
done

# Determinism: one input, two emit-llvm runs, byte-identical output.
if [ -f "$CASES/arithmetic.harmony" ]; then
    "$HB" emit-llvm "$CASES/arithmetic.harmony" >"$TMP/d1" 2>/dev/null
    "$HB" emit-llvm "$CASES/arithmetic.harmony" >"$TMP/d2" 2>/dev/null
    if diff -q "$TMP/d1" "$TMP/d2" >/dev/null; then
        pass=$((pass + 1)); printf 'ok   emit-llvm is deterministic\n'
    else
        fail=$((fail + 1)); printf 'FAIL emit-llvm is deterministic\n'
    fi
fi

# Optimization levels (§19.5): every `-O<level>` compiles and the program's
# behavior is unchanged (a pure speed knob, §14.3). `-O2` is the default.
if [ -f "$CASES/arithmetic.harmony" ]; then
    for lvl in -O0 -O1 -O2 -O3 -Os -Oz -Og -Ofast -O; do
        "$HB" run "$lvl" "$CASES/arithmetic.harmony" >/dev/null 2>&1
        rc=$?
        if [ "$rc" = "20" ]; then
            pass=$((pass + 1)); printf 'ok   run %s (%s)\n' "$lvl" "$CASES/arithmetic.harmony"
        else
            fail=$((fail + 1)); printf 'FAIL run %s (want exit 20, got %s)\n' "$lvl" "$rc"
        fi
    done

    # emit-llvm with no flag: our own IR, byte-deterministic (the milestone
    # property). With an explicit level: the optimizer's output, which differs
    # from ours (folded constants, simplified control flow).
    "$HB" emit-llvm "$CASES/arithmetic.harmony" >"$TMP/plain.ll" 2>/dev/null
    if "$HB" emit-llvm -O2 "$CASES/arithmetic.harmony" >"$TMP/opt.ll" 2>"$TMP/opt.err" &&
       [ -s "$TMP/opt.ll" ] && ! diff -q "$TMP/plain.ll" "$TMP/opt.ll" >/dev/null; then
        pass=$((pass + 1)); printf 'ok   emit-llvm -O2 differs from the unoptimized IR\n'
    else
        fail=$((fail + 1)); printf 'FAIL emit-llvm -O2 (optimized IR missing or identical)\n'
        cat "$TMP/opt.err"
    fi
    if "$HB" emit-llvm -O0 "$CASES/arithmetic.harmony" >/dev/null 2>"$TMP/opt.err"; then
        pass=$((pass + 1)); printf 'ok   emit-llvm -O0 exits 0\n'
    else
        fail=$((fail + 1)); printf 'FAIL emit-llvm -O0\n'
        cat "$TMP/opt.err"
    fi
fi

printf '\n%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
