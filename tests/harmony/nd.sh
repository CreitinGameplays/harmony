#!/usr/bin/env bash
# N-dimensional array tests: fixed `[T; d0, d1, ...]`, runtime-shaped
# `heap([v; d0, d1, ...])`, N-D views `&[T; _, _, ...]`, and `nd::NdVec<T>`.
#
# Covers multi-dimensional literals and indexing, per-axis bounds traps,
# checked shape allocation overflow, slicing/range views, strided views,
# `as_flat`, row-major iteration, mutable views, NdVec construction /
# indexing / reshape / push_outer / axis, and the rejection codes.
set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/tests/env.sh"
HB="$HARMONY"
CASES="$ROOT/tests/harmony/nd"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

pass=0
fail=0
ok()  { pass=$((pass + 1)); printf 'ok   %s\n' "$1"; }
bad() { fail=$((fail + 1)); printf 'FAIL %s\n' "$1"; }

# Positive fixture: run it, require a clean (non-signal) exit, and every
# `// EXPECT-OUT:` line must appear in stdout.
run_fixture() {
    local name="$1"
    local src="$CASES/$name.harmony"
    "$HB" run "$src" >"$TMP/out" 2>"$TMP/err"
    local rc=$?
    if [ "$rc" -ge 128 ] || grep -q "killed by signal" "$TMP/err"; then
        bad "$name (crashed, exit $rc)"
        sed 's/^/     /' "$TMP/err" | head -4
        return
    fi
    local missing=0
    while IFS= read -r line; do
        [ -z "$line" ] && continue
        if ! grep -qF -- "$line" "$TMP/out"; then
            missing=1
            bad "$name (stdout lacks: $line)"
            sed 's/^/     /' "$TMP/out" | head -8
            break
        fi
    done <<EOF
$(sed -n 's|^// EXPECT-OUT: *||p' "$src")
EOF
    if [ "$missing" -eq 0 ]; then
        ok "$name (ran)"
    fi
}

# Error fixture: `check` must reject without crashing and name every code in
# its `// WANT:` header.
error_fixture() {
    local name="$1"
    local src="$CASES/$name.harmony"
    local want
    want="$(sed -n 's|^// WANT: *||p' "$src" | head -1)"
    "$HB" check --all "$src" >"$TMP/out" 2>&1
    local rc=$?
    if [ "$rc" -ge 128 ]; then
        bad "$name (crashed)"
        return
    fi
    if [ "$rc" -eq 0 ]; then
        bad "$name (accepted; expected rejection with $want)"
        return
    fi
    local missing=""
    local code
    for code in $want; do
        if ! grep -q "$code" "$TMP/out"; then
            missing="$missing $code"
        fi
    done
    if [ -z "$missing" ]; then
        ok "$name (rejected with $want)"
    else
        bad "$name (missing$missing)"
        sed 's/^/     /' "$TMP/out" | head -8
    fi
}

# Trap case: compile/run a temp program and require exit 70 plus a matching
# stderr fragment.
trap_case() {
    local name="$1" source="$2" want="$3"
    printf '%b' "$source" > "$TMP/t.harmony"
    "$HB" run "$TMP/t.harmony" >"$TMP/out" 2>"$TMP/err"
    local rc=$?
    if [ "$rc" = "70" ] && grep -qF -- "$want" "$TMP/err"; then
        ok "$name (trap)"
    else
        bad "$name (want trap [$want] exit 70, got exit $rc)"
        sed 's/^/     /' "$TMP/err" | head -4
    fi
}

run_fixture ndview
run_fixture ndvec

error_fixture err-rank
error_fixture err-underscore
error_fixture err-runtime-dim
error_fixture err-mut-immutable
error_fixture err-leaf
error_fixture err-ndvec-slice
error_fixture err-split-immut

trap_case "fixed 2-D axis-1 bounds" \
    'fn main() {\n    let a: [i32; 2, 3] = [[1, 2, 3], [4, 5, 6]];\n    #println("{}\\n", a[0, 5]);\n}\n' \
    "axis 1: index 5, length 3"

trap_case "runtime heap axis-2 bounds" \
    'fn img(h: usize, w: usize) -> Heap<[u8; _, _, _]> { return heap([0u8; h, w, 4]); }\nfn main() {\n    let i = img(3, 4);\n    #println("{}\\n", i[0, 0, 5]);\n}\n' \
    "axis 2: index 5, length 4"

trap_case "view sub-range per-axis bounds" \
    'fn main() {\n    let a: [i32; 3, 4] = [0; 3, 4];\n    let v: &[i32; _, _] = a[1..3, 0..4];\n    #println("{}\\n", v[2, 0]);\n}\n' \
    "axis 0: index 2, length 2"

trap_case "runtime shape allocation overflow" \
    'fn main() {\n    let h = heap([0u8; 1000000000000, 1000000000000]);\n    #println("{}\\n", h[0, 0]);\n}\n' \
    "TRAP  T-OVERFLOW"

trap_case "split_axis_mut bounds" \
    'fn main() {\n    let mut m: [i32; 2, 4] = [[1, 2, 3, 4], [5, 6, 7, 8]];\n    let p = m.split_axis_mut(1, 9);\n    #println("{}\\n", p[0].dim(1));\n}\n' \
    "TRAP  T-INDEX"

trap_case "negative runtime dimension" \
    'fn main() {\n    let n: isize = -1;\n    let h = heap([0u8; n]);\n    #println("{}\\n", h[0]);\n}\n' \
    "TRAP  T-OVERFLOW"

# The AST printer must keep the extra dimensions (the first stays in the
# type-array node's length position, later ones follow as children).
printf 'fn f(a: [i32; 2, 3], b: [u8; 5]) -> i32 { return a[1, 2] as i32 + b[0] as i32; }\nfn main() {}\n' > "$TMP/ast.harmony"
"$HB" --dump-ast check "$TMP/ast.harmony" >"$TMP/ast.out" 2>/dev/null
if grep -q 'type-array' "$TMP/ast.out" && grep -q 'index' "$TMP/ast.out"; then
    ok "parser accepts multi-dim types and index lists"
else
    bad "parser accepts multi-dim types and index lists"
    head -20 "$TMP/ast.out" | sed 's/^/     /'
fi

printf '\n%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
