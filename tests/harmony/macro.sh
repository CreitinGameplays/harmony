#!/usr/bin/env bash
# Scoped AST macro tests (docs/harmony.md §20.5).
#
# Covers lexing (`#`, `...`), all four declaration forms, every parameter
# kind, call-site parsing, module qualification, argument validation, and
# stage-3.5 expansion: eager/lazy arguments, hygiene, scoped returns,
# caller-origin control flow, packs and spreads, provenance limits, and full
# checking of expanded code.
set -u

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/tests/env.sh"
HB="$HARMONY"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

pass=0
fail=0

ok()  { pass=$((pass + 1)); printf 'ok   %s\n' "$1"; }
bad() { fail=$((fail + 1)); printf 'FAIL %s\n' "$1"; }

write() { printf '%b' "$1" > "$TMP/c.harmony"; }

# Build and run; stdout must match the expected text exactly. `run` forwards
# a value as its exit status, so only a signal death (>=128) is a failure.
run_case() {
    local name="$1" want="$2"
    local out
    out="$("$HB" run "$TMP/c.harmony" 2>&1)"
    local rc=$?
    if [ "$rc" -lt 128 ] && [ "$out" = "$want" ]; then
        ok "$name (ran)"
    else
        bad "$name (want output [$want], got [$out], exit $rc)"
    fi
}

# Parse-only success: declarations and calls are grammatically valid.
parse_case() {
    local name="$1"
    if "$HB" --dump-ast check "$TMP/c.harmony" >/dev/null 2>&1; then
        ok "$name"
    else
        bad "$name (expected a clean parse)"
        "$HB" --dump-ast check "$TMP/c.harmony" 2>&1 | head -4 | sed 's/^/     /'
    fi
}

# Full check expected to pass (macro declarations have no runtime effect).
check_case() {
    local name="$1"
    if "$HB" check "$TMP/c.harmony" >/dev/null 2>&1; then
        ok "$name"
    else
        bad "$name (expected a clean check)"
        "$HB" check "$TMP/c.harmony" 2>&1 | head -4 | sed 's/^/     /'
    fi
}

ast_case() {
    local name="$1" want="$2"
    "$HB" --dump-ast check "$TMP/c.harmony" >"$TMP/ast.out" 2>/dev/null
    printf '%s\n' "$want" > "$TMP/ast.want"
    if diff -q "$TMP/ast.want" "$TMP/ast.out" >/dev/null; then
        ok "$name (ast)"
    else
        bad "$name (ast mismatch)"
        diff "$TMP/ast.want" "$TMP/ast.out" | head -12 | sed 's/^/     /'
    fi
}

token_case() {
    local name="$1" want="$2"
    "$HB" --dump-tokens check "$TMP/c.harmony" >"$TMP/tok.out" 2>/dev/null
    printf '%s\n' "$want" > "$TMP/tok.want"
    if diff -q "$TMP/tok.want" "$TMP/tok.out" >/dev/null; then
        ok "$name (tokens)"
    else
        bad "$name (token mismatch)"
        diff "$TMP/tok.want" "$TMP/tok.out" | head -12 | sed 's/^/     /'
    fi
}

# The output contains exactly one STOP and it carries `code`. This is stricter
# than a substring grep: it proves the diagnostic did not cascade.
only_stop_out() {
    local name="$1" want="$2" out="$3"
    local n
    n="$(printf '%s\n' "$out" | grep -c '^STOP')"
    if [ "$n" -eq 1 ] && printf '%s\n' "$out" | grep -q "^STOP  $want"; then
        ok "$name (only $want)"
    else
        bad "$name (wanted one $want, got $n stop(s))"
        printf '%s\n' "$out" | head -6 | sed 's/^/     /'
    fi
}

only_stop_case() {
    local name="$1" want="$2" out
    out="$("$HB" check "$TMP/c.harmony" 2>&1)"
    only_stop_out "$name" "$want" "$out"
}

reject_case() {
    local name="$1" want="$2" out
    out="$("$HB" check "$TMP/c.harmony" 2>&1)"
    if printf '%s\n' "$out" | grep -q "$want"; then
        ok "$name (rejected with $want)"
    else
        bad "$name (wanted $want)"
        printf '%s\n' "$out" | head -4 | sed 's/^/     /'
    fi
}

# ---------------------------------------------------------------- tokens

# Both new spellings survive scanning with their exact source text, and the
# token model exposes `macro` as a keyword.
write 'macro m(xs: expr...) -> expr = xs;\n#m(1, 2);\n'
token_case "scanner emits macro keyword, # and ..." 'kw "macro" kw=macro
ident "m"
punct '"'"'('"'"'
ident "xs"
punct '"'"':'"'"'
ident "expr"
punct '"'"'...'"'"'
punct '"'"')'"'"'
punct '"'"'->'"'"'
ident "expr"
punct '"'"'='"'"'
ident "xs"
punct '"'"';'"'"'
punct '"'"'#'"'"'
ident "m"
punct '"'"'('"'"'
int "1" =1
punct '"'"','"'"'
int "2" =2
punct '"'"')'"'"'
punct '"'"';'"'"'
eof <eof>'

# ---------------------------------------------------------------- declarations

write 'macro log_if(flag: expr, msg: code) {\n    if (!flag) { return; }\n    #eprintln("{}", msg);\n}\nmacro max(a: expr, b: expr) -> expr {\n    let mut best = a;\n    if (b > best) { best = b; }\n    return best;\n}\nmacro square(x: expr) = x * x;\nmacro vec(items: expr...) -> expr {\n    return 0;\n}\n'
parse_case "all four declaration forms"
check_case "macro declarations pass the checker"

write 'macro take(t: type, name: ident, body: block, xs: expr...) -> expr { return 0; }\nfn main() -> i32 {\n    #take(Vec<u8>, x, { let y = 1; }, 1, 2 + 3);\n    return 0;\n}\n'
parse_case "all parameter kinds plus a pack at a call site"

write 'macro id(x: expr) -> expr { return x; }\nmacro twice(x: code) -> expr { return x; }\nfn main() -> i32 {\n    #twice(#id(1));\n    return 0;\n}\n'
parse_case "nested macro call and code argument"

write 'macro all(xs: expr...) -> expr { return 0; }\nfn main() -> i32 {\n    #all();\n    #all(1);\n    #all(1, 2, 3,);\n    return 0;\n}\n'
parse_case "packs accept zero or more arguments and trailing commas"

write 'macro wrap(body: block) { }\nfn main() -> i32 {\n    #wrap({ { let y = 1; } });\n    return 0;\n}\n'
parse_case "block argument with a nested block"

write 'fn log(x: i32) { }\nmacro log(x: expr) { }\nfn main() -> i32 {\n    log(1);\n    #log(2);\n    return 0;\n}\n'
parse_case "a function and a macro may share a name"

# Golden AST: declaration layout, parameter order, pack bit, and the argument
# forms the parser classified for the call.
write 'macro take(t: type, name: ident, body: block, xs: expr...) -> expr {\n    return 0;\n}\nfn main() -> i32 {\n    #take(Vec<u8>, x, { let y = 1; }, 1, 2 + 3);\n    return 0;\n}\n'
ast_case "macro declaration and call shapes" 'program
  macro take #2
    block
      return
        int
    mparam t
    mparam name
    mparam body
    mparam xs #1
  fn main
    type-name i32
    block
      expr-stmt
        macro-call take
          macro-arg type
            type-name Vec
              type-name u8
          macro-arg expr
            path x
          macro-arg block
            block
              let y
                int #1
          macro-arg expr
            int #1
          macro-arg expr
            binary +
              int #2
              int #3
      return
        int'

# ---------------------------------------------------------------- expansion

write 'macro square(x: expr) = x * x;\nfn main() { #println("{}", #square(3)); }\n'
run_case "shorthand expression macro expands inline" "9"

write 'macro log(msg: expr) { #println("{}", msg); }\nfn main() -> i32 {\n    #log(1);\n    return 0;\n}\n'
check_case "valid statement call expands"

write 'macro max(a: expr, b: expr) -> expr { return a; }\nfn main() -> i32 {\n    #max(1, 2);\n    return 0;\n}\n'
check_case "valid expression macro used as a statement"

write 'macro all(xs: expr...) -> expr { return 0; }\nfn main() -> i32 {\n    #all();\n    return 0;\n}\n'
check_case "empty pack call expands"

write 'macro inner(a: expr, b: expr) { #println("{} {}", a, b); }\nmacro all(xs: expr...) { #inner(xs...); }\nfn main() { #all(1, 2); }\n'
run_case "pack spread forwards to another macro" "1 2"

write 'macro max(a: expr, b: expr) -> expr {\n    let mut best = a;\n    if (b > best) { best = b; }\n    return best;\n}\nfn main() {\n    let best = 99;\n    #println("{} {}", #max(3, 7), best);\n}\n'
run_case "macro locals are hygienic and cannot capture the caller" "7 99"

write 'macro shadow(x: expr) -> expr {\n    let x = 2;\n    return x;\n}\nfn main() { #println("{}", #shadow(5)); }\n'
run_case "a macro local may shadow its own parameter" "2"

write 'fn bump(mut n: i32) -> i32 { #println("bump"); n += 1; return n; }\nmacro square(x: expr) = x * x;\nfn main() {\n    let mut n = 2;\n    #println("{}", #square(bump(n)));\n}\n'
run_case "an expr argument evaluates once, not once per use" $'bump\n9'

write 'macro log_if(flag: expr, msg: code) {\n    if (!flag) { return; }\n    #println("{}", msg);\n}\nfn main() {\n    #log_if(true, 42);\n    #log_if(false, 99);\n}\n'
run_case "statement macro return exits only the expansion" "42"

write 'macro all_true(conds: code...) -> expr {\n    for (c : conds) {\n        if (!c) { return false; }\n    }\n    return true;\n}\nfn step1() -> bool { #println("one"); return false; }\nfn step2() -> bool { #println("two"); return true; }\nfn main() {\n    if (#all_true(true, step1(), step2())) { #println("go"); } else { #println("stop"); }\n}\n'
run_case "lazy code pack unrolls and short-circuits" $'one\nstop'

write 'macro twice(body: block) {\n    body;\n    body;\n}\nfn main() {\n    let mut n = 0;\n    #twice({ n += 1; });\n    #println("{}", n);\n}\n'
run_case "a block argument runs at each use" "2"

write 'macro once(body: block) {\n    body;\n    #println("after");\n}\nfn f() -> i32 {\n    #once({ return 7; });\n    return 3;\n}\nfn main() { #println("{}", f()); }\n'
run_case "caller return inside a block argument exits the function" "7"

write 'macro run(body: block) {\n    for (let mut i = 0; i < 3; i += 1) {\n        body;\n    }\n}\nfn main() {\n    for (let mut j = 0; j < 2; j += 1) {\n        #run({ break; });\n        #println("j");\n    }\n    #println("done");\n}\n'
run_case "caller break inside a block breaks the caller loop" "done"

write 'struct P { x: i32; y: i32; }\nmacro swap_field(a: expr, b: expr, field: ident) {\n    let t = a.field;\n    a.field = b.field;\n    b.field = t;\n}\nfn main() {\n    let mut p = P { .x = 1, .y = 2 };\n    let mut q = P { .x = 3, .y = 4 };\n    #swap_field(&mut p, &mut q, x);\n    #println("{} {}", p.x, q.x);\n}\n'
run_case "an ident argument names a field at expansion time" "3 1"

write 'macro bump(v: ident) { v += 1; }\nfn main() {\n    let mut x = 4;\n    #bump(x);\n    #println("{}", x);\n}\n'
run_case "an ident argument names a variable" "5"

write 'macro sizeof_type(T: type) -> expr { return sizeof(T); }\nfn main() { #println("{}", #sizeof_type(i32)); }\n'
run_case "a type argument is a compile-time node" "4"

write 'struct Box<T> { v: T; }\nmacro make(T: type, v: expr) -> expr { return T { .v = v }; }\nfn main() { let b = #make(Box<i32>, 7); #println("{}", b.v); }\n'
run_case "a type argument can head a generic struct literal" "7"

write 'macro sum(items: expr...) -> expr {\n    let mut s = 0;\n    for (x : items) { s += x; }\n    return s;\n}\nfn main() { #println("{}", #sum(1, 2, 3)); }\n'
run_case "a pack unrolls once per argument" "6"

write 'macro debug(fmt: expr, args: expr...) { #eprintln(fmt, args...); }\nfn main() { #debug("{} {}", 1, 2); }\n'
run_case "a pack spread splices call arguments" "1 2"

write 'macro inc(x: expr) = x + 1;\nmacro twice(x: expr) -> expr { return #inc(#inc(x)); }\nfn main() { #println("{}", #twice(5)); }\n'
run_case "macros may call macros with outer substitutions" "7"

printf '%s\n' 'fn double(x: i32) -> i32 { return x * 2; }' 'export macro twice(x: expr) -> expr { return double(x); }' > "$TMP/math.harmony"
printf '%s\n' 'import "math.harmony";' 'fn main() { #println("{}", #math::twice(4)); }' > "$TMP/module.harmony"
out="$("$HB" run "$TMP/module.harmony" 2>&1)"
if [ "$out" = "8" ]; then ok "imported macro resolves in its defining module (ran)"; else bad "imported macro resolves in its defining module (got [$out])"; fi

printf '%s\n' 'const x: i32 = 5;' 'export macro m(v: expr) -> expr { let x = v + 1; return x; }' > "$TMP/math.harmony"
printf '%s\n' 'import "math.harmony";' 'fn main() { #println("{}", #math::m(3)); }' > "$TMP/module.harmony"
out="$("$HB" run "$TMP/module.harmony" 2>&1)"
if [ "$out" = "4" ]; then ok "imported macro locals are not renamed to module items (ran)"; else bad "imported macro locals are not renamed to module items (got [$out])"; fi

write 'macro check() -> expr { #println("check"); return true; }\nfn main() {\n    let ok = false;\n    if (ok && #check()) { #println("yes"); } else { #println("no"); }\n}\n'
run_case "an expansion in a short-circuited operand does not run" "no"

write 'struct P { x: i32; }\nmacro twice(x: expr) = x * 2;\nmethods P {\n    fn show(&self) { #println("{}", #twice(self.x)); }\n}\nfn main() { let p = P { .x = 4 }; p.show(); }\n'
run_case "a macro expands inside a method body" "8"

write 'macro twice(x: expr) = x + x;\nfn gen<T: copy>(v: T) -> T { return #twice(v); }\nfn main() { #println("{}", gen(3)); }\n'
run_case "a macro expands inside a generic function" "6"

write 'enum E { A(i32), B }\nmacro pick(e: expr) -> expr {\n    switch (e) {\n        case A(v): { return v; }\n        case B: { return 9; }\n    }\n}\nfn main() { #println("{} {}", #pick(E::A(4)), #pick(E::B)); }\n'
run_case "scoped returns work from every switch arm" "4 9"

write 'fn log(x: i32) { }\nmacro log(x: expr) { }\nfn main() -> i32 {\n    log(1);\n    #log(2);\n    return 0;\n}\n'
check_case "macro and function namespaces stay separate"

printf '%s\n' 'import "math.harmony";' 'fn main() -> i32 {' '    #max(1, 2);' '    return 0;' '}' > "$TMP/module.harmony"
out="$("$HB" check "$TMP/module.harmony" 2>&1)"
only_stop_out "imported macro needs its module prefix" "NAME-01" "$out"

# ---------------------------------------------------------------- MACRO-01

write 'macro max(a: expr, b: expr) -> expr { return a; }\nfn main() -> i32 {\n    #max(1);\n    return 0;\n}\n'
only_stop_case "too few arguments" "MACRO-01"

write 'macro max(a: expr, b: expr) -> expr { return a; }\nfn main() -> i32 {\n    #max(1, 2, 3);\n    return 0;\n}\n'
only_stop_case "too many arguments" "MACRO-01"

write 'macro pick(a: ident) -> expr { return a; }\nfn main() -> i32 {\n    #pick(1 + 2);\n    return 0;\n}\n'
only_stop_case "ident parameter rejects an expression" "MACRO-01"

write 'macro pick(a: ident) -> expr { return a; }\nfn main() -> i32 {\n    #pick(some::name);\n    return 0;\n}\n'
only_stop_case "ident parameter rejects a qualified path" "MACRO-01"

write 'macro with(body: block) -> expr { return 0; }\nfn main() -> i32 {\n    #with(1);\n    return 0;\n}\n'
only_stop_case "block parameter rejects an expression" "MACRO-01"

write 'macro val(x: expr) -> expr { return x; }\nfn main() -> i32 {\n    #val({ let y = 1; });\n    return 0;\n}\n'
only_stop_case "expr parameter rejects a block" "MACRO-01"

write 'macro declared(t: type) -> expr { return 0; }\nfn main() -> i32 {\n    #declared(1 + 2);\n    return 0;\n}\n'
only_stop_case "type parameter rejects an expression" "MACRO-01"

write 'macro m(a: expr) -> expr { return a; }\nfn main() -> i32 {\n    #m(1...);\n    return 0;\n}\n'
only_stop_case "spread needs a pack parameter" "MACRO-01"

write 'macro m(a: expr, xs: expr...) -> expr { return a; }\nfn main() -> i32 {\n    #m();\n    return 0;\n}\n'
only_stop_case "a pack still needs its fixed arguments" "MACRO-01"

# ---------------------------------------------------------------- MACRO-02

write 'macro log(msg: expr) { }\nfn main() -> i32 {\n    let x: i32 = #log(1);\n    return x;\n}\n'
reject_case "statement macro rejects expression position" "MACRO-02"

write 'macro m(xs: expr..., last: expr) { }\nfn main() -> i32 { return 0; }\n'
only_stop_case "a pack must be the last parameter" "MACRO-02"

write 'fn main() -> i32 {\n    macro m(x: expr) {\n        let y = x + 1;\n        #eprintln("{}", y);\n    }\n    let z = 1;\n    return z;\n}\n'
only_stop_case "macro in a block does not cascade" "MACRO-02"

write 'struct S { x: i32; }\nmethods S {\n    macro m() { let y = 1; }\n    fn get(&self) -> i32 { return self.x; }\n}\nfn main() -> i32 { return 0; }\n'
only_stop_case "macro in a methods block does not cascade" "MACRO-02"

# ---------------------------------------------------------------- expansion diagnostics

write 'macro bad(x: expr) -> expr {\n    if (x) { return 1; }\n}\nfn main() { #println("{}", #bad(true)); }\n'
only_stop_case "an expression macro needs a return on every path" "MACRO-02"

write 'macro bad(x: expr) -> expr { return; }\nfn main() { #println("{}", #bad(1)); }\n'
only_stop_case "return without a value in an expression macro" "MACRO-02"

write 'macro bad() { return 1; }\nfn main() { #bad(); }\n'
only_stop_case "return with a value in a statement macro" "MACRO-02"

write 'macro rec(n: expr) { #rec(n); }\nfn main() { #rec(1); }\n'
only_stop_case "recursive expansion stops at the depth limit" "MACRO-03"

write 'macro bad(items: expr...) {\n    for (x : items) { break; }\n}\nfn main() { #bad(1, 2); }\n'
only_stop_case "break in a pack unroll has no runtime loop" "MACRO-04"

write 'macro bad(items: expr...) {\n    for (x : items) { continue; }\n}\nfn main() { #bad(1); }\n'
only_stop_case "continue in a pack unroll has no runtime loop" "MACRO-04"

write 'macro first() { break; }\nfn main() { #first(); }\n'
only_stop_case "a stray macro break has no loop to exit" "MACRO-04"

write 'macro caller(args: expr...) { }\nmacro m(x: expr) { #caller("{}", x...); }\nfn main() { #m(1); }\n'
only_stop_case "a non-pack spread in a call is rejected" "MACRO-04"

write 'fn f(x: i32) { }\nfn main() { f(1...); }\n'
only_stop_case "an ordinary call spread outside a macro is rejected" "MACRO-04"

write 'macro bad(b: expr) -> expr { if (b) { return 1; } return "no"; }\nfn main() { #println("{}", #bad(true)); }\n'
only_stop_case "macro return types must agree" "TYPE-01"

write 'struct O { v: i32; }\nmacro bad(s: expr) {\n    let t = s;\n    let u = s;\n}\nfn main() {\n    let s = O { .v = 1 };\n    #bad(s);\n}\n'
reject_case "moving an eager argument twice is MOVE-01" "MOVE-01"

write 'macro bad() -> expr { let x = 1; return &x; }\nfn main() { let r = #bad(); #println("{}", *r); }\n'
only_stop_case "a reference cannot escape its macro expansion" "LIFE-01"

write 'macro bad(p: expr) -> expr { return p as raw i32; }\nfn main() {\n    let n: i32 = 1;\n    let q = #bad(n);\n}\n'
reject_case "a macro cannot hide an unchecked cast" "UNCK-01"

write 'macro debug(fmt: expr, args: expr...) { #eprintln(fmt, args...); }\nfn main() { #debug("{} {}", 1); }\n'
reject_case "expanded format calls still obey FMT-01" "FMT-01"

# ---------------------------------------------------------------- syntax

write 'macro m(x) { }\nfn main() -> i32 { return 0; }\n'
only_stop_case "parameter without a kind" "SYN-05"

write 'macro m(x: bogus) { }\nfn main() -> i32 { return 0; }\n'
only_stop_case "unknown parameter kind" "SYN-05"

write 'macro m x { }\nfn main() -> i32 { return 0; }\n'
only_stop_case "missing parameter list" "SYN-05"

write 'macro (x: expr) { }\nfn main() -> i32 { return 0; }\n'
only_stop_case "missing macro name" "SYN-05"

write 'macro m(x: expr)\nfn main() -> i32 { return 0; }\n'
only_stop_case "missing macro body" "SYN-05"

write 'macro m() -> value { }\nfn main() -> i32 { return 0; }\n'
only_stop_case "expression macro needs the word expr" "SYN-05"

write 'macro m() = ;\nfn main() -> i32 { return 0; }\n'
only_stop_case "shorthand needs an expression" "SYN-05"

write 'fn main() -> i32 { #(); return 0; }\n'
only_stop_case "call without a name" "SYN-05"

write 'macro m() { }\nfn main() -> i32 { #m; return 0; }\n'
only_stop_case "call without an argument list" "SYN-05"

# A bad declaration header still owns a balanced body. Recovery must skip the
# whole declaration, not report SYN-05 for each statement inside it.
write 'macro bad(x expr) {\n    let y = 1;\n    let z = 2;\n}\nfn main() -> i32 { return 0; }\n'
only_stop_case "malformed declaration recovery skips its body" "SYN-05"

# ---------------------------------------------------------------- names

write 'macro m() { }\nmacro m() { }\nfn main() -> i32 { return 0; }\n'
only_stop_case "duplicate macro name" "NAME-03"

write 'macro m(a: expr, a: expr) { }\nfn main() -> i32 { return 0; }\n'
only_stop_case "duplicate parameter name" "NAME-03"

write 'fn main() -> i32 { #nope(1); return 0; }\n'
only_stop_case "unknown macro" "NAME-01"

# ---------------------------------------------------------------- formatter

# The canonical printer must keep `#` glued to its name, `...` attached to the
# parameter, and the token stream unchanged.
write 'macro m( xs: expr... )->expr{return 0;}\nfn main()->i32{#m(1,2);return 0;}\n'
"$HB" fmt "$TMP/c.harmony" >"$TMP/one.harmony" 2>/dev/null
"$HB" fmt "$TMP/one.harmony" >"$TMP/two.harmony" 2>/dev/null
if cmp -s "$TMP/one.harmony" "$TMP/two.harmony" \
   && grep -q '#m(1, 2);' "$TMP/one.harmony" \
   && grep -q 'xs: expr\.\.\.' "$TMP/one.harmony"; then
    ok "formatter keeps macro spellings and is idempotent"
else
    bad "formatter keeps macro spellings and is idempotent"
    head -8 "$TMP/one.harmony" | sed 's/^/     /'
fi

"$HB" --dump-tokens "$TMP/c.harmony" >"$TMP/src.toks" 2>/dev/null
"$HB" --dump-tokens "$TMP/one.harmony" >"$TMP/fmt.toks" 2>/dev/null
if cmp -s "$TMP/src.toks" "$TMP/fmt.toks"; then
    ok "formatting preserves the macro token stream"
else
    bad "formatting preserves the macro token stream"
    diff "$TMP/src.toks" "$TMP/fmt.toks" | head -12 | sed 's/^/     /'
fi

printf '\n%s passed, %s failed\n' "$pass" "$fail"
[ "$fail" -eq 0 ]
