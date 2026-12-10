#!/usr/bin/env bash
# Scoped AST macro front-end tests (docs/harmony.md §20.5).
#
# This milestone covers lexing (`#`, `...`), all four declaration forms, every
# parameter kind, call-site parsing, module qualification, and the checker's
# argument validation. Expansion is deliberately not implemented yet, so a
# well-formed call must stop with exactly one ICE-01. Anything malformed must
# report its own diagnostic instead of reaching that boundary.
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

# Parse-only success: declarations and calls are grammatically valid even
# though the checker stops at the expansion boundary.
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

write 'macro log_if(flag: expr, msg: code) {\n    if (!flag) { return; }\n    eprintln("{}", msg);\n}\nmacro max(a: expr, b: expr) -> expr {\n    let mut best = a;\n    if (b > best) { best = b; }\n    return best;\n}\nmacro square(x: expr) = x * x;\nmacro vec(items: expr...) -> expr {\n    return 0;\n}\n'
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

# ---------------------------------------------------------------- expansion boundary

# A well-formed call is accepted through validation and then stops at the
# deliberate milestone boundary. Exactly one ICE-01 is the success signal.
write 'macro log(msg: expr) { }\nfn main() -> i32 {\n    #log(1);\n    return 0;\n}\n'
only_stop_case "valid statement call reaches the expansion boundary" "ICE-01"

write 'macro max(a: expr, b: expr) -> expr { return a; }\nfn main() -> i32 {\n    #max(1, 2);\n    return 0;\n}\n'
only_stop_case "valid expression macro used as a statement" "ICE-01"

write 'macro all(xs: expr...) -> expr { return 0; }\nfn main() -> i32 {\n    #all();\n    return 0;\n}\n'
only_stop_case "empty pack call is well formed" "ICE-01"

write 'macro all(xs: expr...) -> expr { return 0; }\nfn main() -> i32 {\n    #all(1, 2, 3...);\n    return 0;\n}\n'
only_stop_case "spread argument on a pack is well formed" "ICE-01"

write 'fn log(x: i32) { }\nmacro log(x: expr) { }\nfn main() -> i32 {\n    log(1);\n    #log(2);\n    return 0;\n}\n'
only_stop_case "macro and function namespaces stay separate" "ICE-01"

printf '%s\n' 'export macro max(a: expr, b: expr) -> expr { return a; }' > "$TMP/math.harmony"
printf '%s\n' 'import "math.harmony";' 'fn main() -> i32 {' '    #math::max(1, 2);' '    return 0;' '}' > "$TMP/module.harmony"
out="$("$HB" check "$TMP/module.harmony" 2>&1)"
only_stop_out "imported macro resolves under its module prefix" "ICE-01" "$out"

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

write 'fn main() -> i32 {\n    macro m(x: expr) {\n        let y = x + 1;\n        eprintln("{}", y);\n    }\n    let z = 1;\n    return z;\n}\n'
only_stop_case "macro in a block does not cascade" "MACRO-02"

write 'struct S { x: i32; }\nmethods S {\n    macro m() { let y = 1; }\n    fn get(&self) -> i32 { return self.x; }\n}\nfn main() -> i32 { return 0; }\n'
only_stop_case "macro in a methods block does not cascade" "MACRO-02"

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
