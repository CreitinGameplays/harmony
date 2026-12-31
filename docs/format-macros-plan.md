# Print and format macros

The goal is to replace the compiler’s special-cased output calls with seven
library macros and one compile-time intrinsic, `#__format_into`. There will
be no runtime format parser or variadic functions. The retired compiler and
the deferred C backend are outside this migration.

## Surface

| Module | Macro | Result |
|---|---|---|
| `core::fmt` | `#write(sink, fmt, args...)` | Write to a mutable sink |
| `core::fmt` | `#writeln(sink, fmt, args...)` | Write, then one newline |
| `alloc::string` | `#format(fmt, args...)` | Return an owned `String` |
| `std::io` | `#print(fmt, args...)`, `#println(fmt, args...)` | Write to stdout, with a newline for `#println` |
| `std::io` | `#eprint(fmt, args...)`, `#eprintln(fmt, args...)` | Write to stderr, with a newline for `#eprintln` |

Hosted builds expose all seven in the implicit prelude. Freestanding builds
(`--freestanding`) expose only `#write` and `#writeln`; formatter helpers
reached from these macros must not depend on allocation or OS I/O. Adding
`--with-alloc` with custom allocator hooks re-enables `#format` in
freestanding mode. The
compiler discovers the macro modules by scanning for unqualified prelude
spellings, merges them under their normal module namespaces, and resolves
unqualified calls to those qualified macros only when no user macro of the
same name exists. The renderer lives in `library/alloc/diagfmt.hr` and must keep its output
stable. Owned `String` lives in `library/alloc/string.hr`; `library/core/str.hr`
holds the allocation-free `&str` views and UTF-8 helpers.
provides `#format` without moving that type as part of this change.

## Intrinsic and ordering

1. Parse the literal at macro expansion time. Store literal spans, escapes,
   and parsed placeholder specs in the expanded tree. Reject missing or
   nonliteral formats, malformed specifiers, and arity mismatches with
   `FMT-01`. There is no zero-argument `#println()`; use `#println("")`.
2. Use `code...` for values and lazy forwarding for the sink and format
   operands. Ordinary eager `expr` macro binding would hide the format literal
   and evaluate the sink too soon. Use hygienic bindings, preserving the
   caller's diagnostic spans.
3. Make lowering type-aware: evaluate each argument once, left to right, before
   evaluating the sink. Copy copyable values, shared-borrow owning places, and
   materialize owning rvalues in block-local temporaries before borrowing.
   Argument types are unavailable during AST macro expansion; finish this
   lowering after typing and make the resulting borrows visible to borrow
   checking.
4. Evaluate the sink once, then emit ordinary method calls for literal
   segments and value formatting. The lowering must own the trailing newline
   operation too: a wrapper that calls `sink.write_byte` separately would
   either evaluate a sink expression twice or bind it before the arguments.
   Use an internal newline flag or equivalent expansion metadata, not a
   second formatting intrinsic.
5. Resolve `write_str` and `write_byte` through normal method lookup. For
   values, use `show` for `{}` and `show_spec` for specs, with library helpers
   for primitives. Report unsupported argument/spec combinations as
   `FMT-01`. After removing legacy builtins, suggest the macro with a
   `NAME-02` hint only for an unresolved bare call, not a user-defined
   function of the same name.

`FmtSpec` contains a minimum width, optional precision, a `FmtStyle`
(`Default`, `Debug`, `Hex`, `UpperHex`) and the zero-fill flag. Support `{}`,
`{?}`, `{:N}`, `{:.P}`, `{:x}`, `{:X}`, zero-fill `{:0N}`, `{{` and `}}`.
Width and precision count Unicode scalar values and string precision must
preserve UTF-8 boundaries. Zero-fill pads after a leading sign for signed
integers and floats (`-0012`, `-0003.14`); a bare `{:0}` has no width and no
effect. Floats use fixed decimal formatting: `{}` shows up to six rounded
fractional digits with trailing zeros trimmed and integral values keeping
`.0`; `{:.0}` omits the decimal point; explicit `{:.P}` prints exactly `P`
digits, computing up to 12 and streaming any further zeros. NaN/±infinity are
supported, `{:x}`/`{:X}` on floats is rejected with `FMT-01`. Structural debug
output must use deterministic field order.

## Rollout

- [x] Add `FmtSpec` and `FmtStyle`, `String` sink methods, and stdout/stderr
  sink adapters over `std/sys.hr`. Process stream adapters retry interrupted
  writes and finish partial writes. `String.write_byte` accepts ASCII only;
  send non-ASCII text with `write_str` so a safe sink call preserves UTF-8.
- [x] Implement allocation-free primitive formatters. Specify and test
  signed hex, width, precision, zero-fill, and floating-point edge cases.
  Unsigned decimal and both hex cases already have caller-buffer digit
  helpers, for signed and unsigned values. Signed conversion uses a leading
  minus sign. `core/fmt.hr` wraps those digits in stack-owned buffers with
  borrowed string views and formats fixed-decimal floats, including finite
  magnitudes beyond i64 via exact mantissa-to-decimal conversion. The
  intrinsic creates and retains these buffers for integer, float, character,
  boolean, and text fields.
  Integer, character, boolean, float, and text width padding streams to the
  sink. Text width and precision count Unicode scalar values; precision
  truncates only on UTF-8 boundaries. Zero-fill emits padding after the sign
  for signed integers and floats.
- [x] Add the staged intrinsic, type-aware lowering, library macros, and the
  implicit prelude. Verify the macros in explicitly imported fixtures before
  adding them to the implicit prelude; hosted programs now resolve all seven
  unqualified spellings, while `--freestanding` resolves only `#write` and
  `#writeln` from the core formatting helpers.
  - [x] Parse and validate specs and arity at expansion time. Lower
    literal-only plans to ordinary sink calls through the `core/fmt.hr`
    `#write`/`#writeln` wrappers. Keep that module out of the compiler's
    import graph until the seed understands macros.
  - [x] Lower plain `{}` for `&str` and custom `show` methods. Check types
    before deciding whether a capture copies, borrows a place, or owns a
    temporary. Evaluate captures left to right before the sink.
  - [x] Add explicitly imported wrappers for all seven macros. Newline
    wrappers pass a flag to the same intrinsic, and `#format` uses its
    expression form to return the owned sink.
  - [x] Lower specs and primitive values (apart from `&str`) before using
    the wrappers to migrate callers.
    Decimal, debug, hex, and zero-filled integers, Unicode characters,
    booleans, floats, and strings are lowered through library helpers.
    Integer, character, boolean, float, and string width, string precision,
    float fixed precision, and combined string width/precision are supported;
    unsupported combinations are rejected with `FMT-01`. Character debug
    output quotes Unicode scalars and escapes delimiters, common controls and
    the remaining C0/C1 controls.
  - [x] Dispatch explicit specs on custom types to `show_spec` with a
    library-constructed `FmtSpec`; plain `{}` continues to use `show`.
  - [x] Lower `{?}` on `&str` through `core/fmt_debug.hr`: stream a quoted,
    escaped Unicode segment view to the sink. Reject malformed UTF-8 instead
    of emitting a partial escape.
- [x] Qualify a macro-capable seed **before** migrating the compiler’s own
  source. The frozen seed must be able to parse and expand everything it
  compiles. Do not edit the retired bootstrap compiler or silently change the
  pinned seed. `stage0-v2` (assets `harmony-seed` and `SHA256SUMS`) introduced
  macro support; `stage0-v3` is the folded-module seed that compiles the tree
  after the merge, and `make verify-seed` checks the pin.
- [x] Migrate the compiler, library, tests, fuzz generators, and maintained
  examples. Golden outputs stayed byte-identical, with embedded final newlines
  dropped where the old fixture already expected one.
- [x] Remove legacy output call recognition, `lc_put_*` formatter lowering,
  and unused runtime formatting hooks. Raw I/O and trap reporting remain.
  The language reference, keyword catalogue, plan, and diagnostic help
  (`FMT-01`, `NAME-02`) describe the macro surface; unresolved legacy bare
  calls emit `NAME-02`, while matching user functions still win.
- [x] Add tree-sitter-harmony corpus coverage for all seven public spellings
  (`language-extension/zed/harmony/grammars/harmony/test/corpus/format_macros.txt`).
  The grammar parses these invocations; the highlighting queries highlight
  the final component of a qualified macro name.

## Verification

Run the sink tests for Unicode text, ASCII bytes, both file descriptors, and
the invalid-byte trap. For the macro rollout, cover every listed specifier,
new String construction, custom sinks and custom `show`/`show_spec`, missing
methods, diagnostics under nested forwarding, empty output and blank lines,
and exact stdout/stderr bytes (`EXPECT-STDOUT-B64` / `EXPECT-STDERR-B64`).
Ownership tests prove an owning local survives formatting, an owning temporary
drops once, argument side effects precede sink evaluation, and a nested print
or argument trap cannot leave a partially emitted outer message. A
side-effecting sink operand is proven to be evaluated once even with
`#writeln`. The prelude tests cover hosted no-import spellings and the
`--freestanding` subset (`format-macro-prelude.harmony`,
`tests/harmony/freestanding/prelude_write.harmony` (moved from the old
`format-macro-freestanding.harmony` fixture), `format-macro-ownership.harmony`,
`format-macro-nested-trap.harmony`, and the freestanding error fixtures). Run
`make test`, `make test-fuzz2`, and `make qualify-seed` serially; compare
repeated LLVM output and confirm no `lc_put_*` references remain after
cutover.
