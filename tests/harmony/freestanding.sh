#!/usr/bin/env bash
# Freestanding / no-core build modes, hooks, intrinsics, and flags.
set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/tests/env.sh"
HB="$HARMONY"
CASES="$ROOT/tests/harmony/freestanding"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

pass=0
fail=0

ok()   { pass=$((pass + 1)); printf 'ok   %s\n' "$1"; }
bad()  { fail=$((fail + 1)); printf 'FAIL %s\n' "$1"; }

flags_of() { sed -n 's|^// FLAGS: *||p' "$1" | head -1; }
want_of()  { sed -n 's|^// WANT: *||p' "$1" | head -1; }

positive() {
    local src="$1" name flags rc
    name="$(basename "$src" .harmony)"
    flags="$(flags_of "$src")"
    # shellcheck disable=SC2086
    "$HB" $flags check "$src" >"$TMP/out" 2>&1
    rc=$?
    if [ "$rc" -eq 0 ]; then ok "$name check"; else bad "$name check (exit $rc)"; sed 's/^/     /' "$TMP/out" | head -5; fi
}

negative() {
    local src="$1" name flags want rc
    name="$(basename "$src" .harmony)"
    flags="$(flags_of "$src")"
    want="$(want_of "$src")"
    # shellcheck disable=SC2086
    "$HB" $flags check "$src" >"$TMP/out" 2>&1
    rc=$?
    if [ "$rc" -ne 0 ] && grep -q "$want" "$TMP/out"; then
        ok "$name rejected with $want"
    else
        bad "$name (want $want, exit $rc)"
        sed 's/^/     /' "$TMP/out" | head -5
    fi
}

positive "$CASES/prelude_write.harmony"
positive "$CASES/core-all.harmony"
negative "$CASES/missing_on_trap.harmony"
negative "$CASES/heap_no_alloc.harmony"
positive "$CASES/with_alloc.harmony"
positive "$CASES/alloc-hooks.harmony"
positive "$CASES/volatile.harmony"
negative "$CASES/no_core.harmony"

# Volatile raw-pointer intrinsics emit LLVM volatile operations.
"$HB" emit-llvm --freestanding "$CASES/volatile.harmony" >"$TMP/vol.ll" 2>/dev/null
if grep -q 'store volatile i8' "$TMP/vol.ll" && grep -q 'load volatile i8' "$TMP/vol.ll"; then
    ok "volatile intrinsics emit LLVM volatile load/store"
else
    bad "volatile intrinsics emit LLVM volatile load/store"
fi

# --with-alloc wires lc_alloc to the user hook and traps T-OOM on null.
"$HB" emit-llvm --freestanding --with-alloc "$CASES/alloc-hooks.harmony" >"$TMP/alloc.ll" 2>/dev/null
if grep -q 'call ptr @harmony__harmony_alloc(i64 %n, i64 8)' "$TMP/alloc.ll" \
   && grep -q 'call void @lc_trap(i64 6' "$TMP/alloc.ll" \
   && grep -q 'define void @lc_dealloc' "$TMP/alloc.ll"; then
    ok "with-alloc lc_alloc calls harmony_alloc and traps T-OOM on null"
else
    bad "with-alloc lc_alloc calls harmony_alloc and traps T-OOM on null"
    grep -E 'harmony_alloc|lc_trap\(i64 6|define.*lc_dealloc' "$TMP/alloc.ll" | head -8
fi

# trap-locs full includes the source path table; minimal/none omit it.
"$HB" emit-llvm --freestanding --trap-locs=full "$CASES/prelude_write.harmony" >"$TMP/full.ll" 2>/dev/null
"$HB" emit-llvm --freestanding --trap-locs=minimal "$CASES/prelude_write.harmony" >"$TMP/min.ll" 2>/dev/null
"$HB" emit-llvm --freestanding --trap-locs=none "$CASES/prelude_write.harmony" >"$TMP/none.ll" 2>/dev/null
if grep -q '@.hfile' "$TMP/full.ll" && ! grep -q '@.hfile' "$TMP/min.ll" && ! grep -q '@.hfile' "$TMP/none.ll"; then
    ok "trap-locs strips the source path table"
else
    bad "trap-locs strips the source path table"
fi

# A bare-metal image links with no hostmain, libc, or hosted rt.c.
if "$HB" build --freestanding "$CASES/bare_start.harmony" -o "$TMP/bare.bin" >"$TMP/build.out" 2>&1 \
   && [ "$(head -c 4 "$TMP/bare.bin" | od -An -tx1 | tr -d ' \n')" = "7f454c46" ] \
   && nm "$TMP/bare.bin" 2>/dev/null | grep -q ' T _start' \
   && nm "$TMP/bare.bin" 2>/dev/null | grep -q 'harmony__on_trap'; then
    ok "freestanding build produces ELF with user _start/on_trap"
else
    bad "freestanding build produces ELF with user _start/on_trap"
    sed 's/^/     /' "$TMP/build.out" | head -8
fi

# The allocation-free core links and runs with zero allocator/OS symbols.
if "$HB" build --freestanding "$CASES/core-all.harmony" -o "$TMP/core.bin" >"$TMP/core.out" 2>&1 \
   && [ -x "$TMP/core.bin" ] \
   && ! nm "$TMP/core.bin" 2>/dev/null | grep -qE 'lc_os_|lc_thread_|harmony__harmony_alloc' \
   && ! objdump -d "$TMP/core.bin" 2>/dev/null | grep -qE 'call.*<(lc_alloc|lc_os_)'; then
    ok "allocation-free core links in freestanding mode with zero OS/allocator calls"
else
    bad "allocation-free core links in freestanding mode with zero OS/allocator calls"
    sed 's/^/     /' "$TMP/core.out" | head -8
    nm "$TMP/core.bin" 2>/dev/null | grep -E 'lc_os_|lc_thread_|harmony__harmony_alloc' | head -5
    objdump -d "$TMP/core.bin" 2>/dev/null | grep -E 'call.*<(lc_alloc|lc_os_)' | head -5
fi

# --target, --entry, and --no-rt-mem are accepted and affect the link.
cat > "$TMP/custom.harmony" <<'EOF'
export fn on_trap(code: trap::TrapCode, loc: trap::Location) -> never { while (true) { } }
export extern "C" fn my_entry() -> never { while (true) { } }
EOF
if "$HB" build --freestanding --target=x86_64-none --entry=my_entry --no-rt-mem \
       "$TMP/custom.harmony" -o "$TMP/custom.bin" >"$TMP/custom.out" 2>&1 \
   && nm "$TMP/custom.bin" 2>/dev/null | grep -q ' T my_entry'; then
    ok "target/entry/no-rt-mem build"
else
    bad "target/entry/no-rt-mem build"
    sed 's/^/     /' "$TMP/custom.out" | head -8
fi

printf '\n%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
