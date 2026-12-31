# chord — package manager and build tool

> **Status: design proposal — not implemented.** The current compiler
> (`harmony` 1.0 beta) parses only local quoted imports, `import "path.harmony";`.
> Unquoted package imports, `.hlib` containers, `chord.toml` and the `chord`
> binary are future work. The compiler-side bare-metal build modes they will
> configure are already implemented as CLI flags — see `docs/freestanding.md`.
> Nothing in this document changes the v1 compiler until the corresponding
> roadmap phase lands. Section references (§) point into `docs/harmony.md`.

`chord` is Harmony's package manager and build tool. It owns dependency
resolution, reproducible builds, content-addressed caching and the
supply-chain `unchecked` audit. The compiler stays a pure translator; `chord`
is the tool that feeds it modules and links the result.

---

## 1. Import rules: local files vs. libraries

Just like C separates `#include "local.h"` from `#include <lib.h>`, Harmony
separates local source files from compiled `.hlib` libraries at the syntax
level:

| Import kind | Syntax | Resolves from | Namespace bound |
|---|---|---|---|
| **Local file** | `import "geometry.harmony";`<br>`import "../util/net.hr";` | Relative to the importing file (`.harmony` or `.hr` required) | File stem (`geometry::`, `net::`) |
| **Standard library** | `import std::fs;`<br>`import std::thread;` | `std.hlib` in the pinned toolchain | Final segment (`fs::`, `thread::`) |
| **Third-party library** | `import json;`<br>`import json::stream;` | Dependency `.hlib` declared in `chord.toml` | Final segment (`json::`, `stream::`) |

### Grammar update (planned; extends §18)

The current grammar is `import = "import" STRING ";"`. The planned extension is:

```ebnf
import = "import" ( STRING | path ) [ "as" ID ] ";" ;
path   = ID { "::" ID } ;
```

`as` is already a keyword (the cast operator), so this adds no new reserved
word. An alias lets callers disambiguate two libraries that share a submodule
name, e.g. `import foo::config as foo_cfg;`.

### Compiler and diagnostic rules (`NAME-04`)

- **Quoted imports must be local source files.** `import "std/fs";` or
  `import "json";` is a `NAME-04` stop with the fix hint: *quoted imports are
  for local `.harmony`/`.hr` files; write `import std::fs;` for libraries.*
- **Unquoted imports must be known packages.** `import geometry;` when
  `geometry` is not a dependency in `chord.toml` (but `geometry.harmony` exists
  next to the importer) suggests: *did you mean `import "geometry.harmony";`?*
- **Cross-module merging.** Local `.harmony`/`.hr` files in the same package
  are merged and checked as one unit. An unquoted import crosses a clean
  **`.hlib` package boundary** and honours `export` visibility strictly, so
  package-private items never leak.

### Example

```c
import std::fs;                   // std.hlib -> fs::...
import json;                      // json.hlib (chord.toml) -> json::...
import json::stream;              // submodule inside json.hlib -> stream::...
import "models/user.harmony";     // local file -> user::...

fn main() {
    let raw = fs::read_to_string("data.json").or_trap("missing file");
    let doc = json::parse(raw.as_str());
    let u = user::from_json(&doc);
}
```

### Compatibility with the current compiler

- Today only the quoted form is parsed and resolved. Adding unquoted imports
  and `as` aliases is a parser + loader feature with its own tests; it must
  keep every existing quoted-import program working.
- The standard library is still the implicit prelude plus compiler-known lang
  items (§19.8.9); `std.hlib` is the planned delivery mechanism for the same
  split (§19.8.10).

---

## 2. The `~/.harmony/` directory layout

Harmony §19.8.10 requires `std` lang items (`Maybe`, `Range`, `Heap`) to ship
pinned to the compiler version. The compiler, `std.hlib`, runtime objects and
diagnostic data therefore live together under `toolchains/`, while third-party
sources and build artifacts stay separate:

```text
~/.harmony/
├── config.toml                       ← global settings (registry URL, default jobs, audit policy)
├── bin/                              ← user-installed binaries (`chord install`) + `harmony`/`chord` shims
│
├── toolchains/                       ← compiler + stdlib + runtime, pinned together (§19.8.10)
│   └── 0.3.3-x86_64-linux/
│       ├── bin/
│       │   ├── harmony               ← compiler driver
│       │   └── chord                 ← package manager / build tool
│       ├── lib/
│       │   ├── std.hlib              ← precompiled standard library
│       │   └── rt.o                  ← freestanding runtime + hostmain/llvmc shim (+ rt.bc / rt.h)
│       ├── src/                      ← read-only stdlib `.harmony` files (for LSP & error stories)
│       └── data/                     ← diagnostic wording, `explain` pages, `NAME-02` hints (§19.8.7)
│
├── registry/                         ← immutable downloaded third-party packages
│   ├── index/                        ← registry metadata cache
│   └── src/
│       └── <pkg>-<ver>-<sha256>/     ← unpacked, read-only package source + chord.toml
│
└── cache/                            ← content-addressed build cache (safe to wipe anytime)
    ├── hlib/                         ← `<build_hash>.hlib` compiled dependencies & workspace libs
    ├── obj/                          ← `<mod_hash>.o` / `<mod_hash>.c` / `<mod_hash>.ll` per module
    └── tmp/                          ← staging area for atomic renames (parallel-worker safe)
```

### Why keep `src/` next to `std.hlib`?

- During normal compilation, `harmony` **reads only `std.hlib`** — it never
  re-parses or re-type-checks dozens of stdlib files on every build.
- Read-only `src/` alongside it enables IDE jump-to-definition (`Vec::push`)
  and lets Harmony's timeline diagnostics (§16.2) render real source snippets
  when an error involves a standard-library type.

---

## 3. The `.hlib` format (compiled library container)

A Harmony library cannot be a bare native `.o` or `.a` archive because of four
language requirements:

1. **Generics and monomorphization (§5.8):** `Stack<T>` or `Vec<T>` cannot be
   lowered to machine code until the caller supplies `T`.
2. **AST macros:** exported `macro` definitions must be stored as ASTs so
   callers can expand them before type checking (§20.5, future).
3. **Dual backends (§19.4, §19.4b):** both native LLVM (`--backend=llvm-c`)
   and portable C11 (`--emit=c`) must be able to consume the same library.
4. **`unchecked` auditability (§13.8):** `audit` and `--deny-unchecked` must
   inspect every `unchecked` site inside precompiled dependencies.

### Section layout

A `.hlib` file is a deterministic container (magic header `HLIB\x01`, zero
timestamps, fixed section order):

| Section | Contents | Role |
|---|---|---|
| **`HEAD`** | Format version, Harmony compiler ABI tag, package name/semver, deterministic source+dep hash | Rejects mismatched compiler ABIs cleanly |
| **`META`** | Exported module tree (`json`, `json::stream`), signatures (`struct`, `enum`, `const`, `fn`, `methods`, `abilities`), `life` specs, `copy`/`eq`/`ord` bounds, `macro` ASTs | Drives type checking, import resolution and IDE autocomplete without parsing `.harmony` source |
| **`IR`** | Typed CFG-IR (§19.1 stages 5/7) for generic functions, inlineable helpers and non-generic bodies | Enables downstream monomorphization, cross-compilation and `--emit=c` generation |
| **`AUDIT`** | Manifest of every `unchecked` site (module, line, tag, reason, line count) + `extern "C"` declarations + native link libs | Powers instant `chord audit` and dependency safety policies without reading source |
| **`OBJ`** *(optional)* | Precompiled native `.o` code for non-generic exported functions, tagged with `(target, opt_level, backend)` | Fast path: a matching tag skips codegen and sends `.o` straight to LLD |

### How `std.hlib` fits in

- `toolchains/<ver>/lib/std.hlib` ships with **`OBJ` pre-populated for `-O2`
  on the host target**. A user build links `std`'s precompiled machine code
  directly, in milliseconds.
- With `-Os`, `--emit=c` or `--target=<other>`, `harmony` ignores `std.hlib`'s
  `OBJ` section, lowers what it needs from `IR`, and caches the result in
  `~/.harmony/cache/obj/`.
- `std` and third-party dependencies use **the same `.hlib` loader** in the
  compiler.

---

## 4. Content-addressed caching (`~/.harmony/cache/`)

Harmony's IR and object output are already byte-deterministic (§19.4 — no
timestamps, PIDs or absolute host paths). `chord` keys every cached `.hlib`
and `.o` by a cryptographic hash:

```text
cache_key = sha256(
    compiler_abi_version,
    target_triple,
    backend,                  // "llvm-c" | "clang" | "c11"
    opt_level,                // "-O0" .. "-O3", "-Os", etc.
    deny_unchecked,           // bool
    normalized_source_hash,   // logical paths only (e.g. `@pkg/src/stream.harmony`)
    dep_hlib_hashes[]         // sorted list of direct dependency `.hlib` hashes
)
```

- Different optimization levels (`-O2` vs `-O3`) or backends (`llvm-c` vs
  `c11`) coexist in `cache/` without clobbering each other.
- Parallel compiler workers write into `cache/tmp/` and atomically rename into
  `cache/hlib/` or `cache/obj/`.

---

## 5. Project structure and `chord.toml`

### Standard project layout

```text
my_app/
├── chord.toml          ← manifest (package info, deps, safety policy, declarative C FFI)
├── chord.lock          ← exact pinned versions, SHA-256 checksums and audit hashes
├── src/
│   ├── main.harmony    ← binary entry point (`fn main()`)
│   ├── lib.harmony     ← library root (exposed as `import my_app;`)
│   └── stream.harmony  ← library submodule (exposed as `import my_app::stream;`)
├── tests/              ← integration tests (`chord test`)
└── build/              ← local outputs (executable, `my_app.hlib`, project `.o`s)
```

### `chord.toml` and the supply-chain `unchecked` policy

Unlike Cargo or npm, `chord` turns Harmony's auditable `unchecked` model (§13)
into a **dependency security gate**:

```toml
[package]
name = "web_server"
version = "0.1.0"
harmony = "1.0"
# mode = "hosted"              # hosted (default) or freestanding (core.hlib only)
# alloc = true                 # freestanding only: opt into alloc.hlib + custom hooks

[build]
# target = "x86_64-none"       # cross target (empty = host)
# entry = "_start"             # freestanding ELF entry symbol
# linker_script = "kernel.ld"  # optional linker script
# trap_locs = "full"           # full | minimal | none

[dependencies]
http = "1.2.0"
json = "0.4.1"
sqlite_bind = "0.9.0"

[safety]
# Equivalent to --deny-unchecked on your own application code
deny_unchecked = true

# Only these dependencies are allowed to contain `unchecked` blocks/fns.
# If any other dependency adds `unchecked` (even in a patch update), the build stops!
allow_unchecked_deps = ["sqlite_bind"]

[native]
# Declarative C/assembly FFI linking instead of arbitrary build scripts.
# The compiler currently accepts one transitional --link-obj=<file.o> object
# for freestanding builds; chord will assemble/compile this list instead.
system_libs = ["sqlite3"]
# c_sources = ["c_src/shim.c"]
# asm_sources = ["boot/entry.S"]
```

Build modes map to compiler flags today (`docs/freestanding.md`):
`mode = "hosted"` is the default; `mode = "freestanding"` is
`--freestanding`; `alloc = true` adds `--with-alloc` (requiring
`harmony_alloc`/`harmony_dealloc`); `--no-core` is the boot-stub mode with no
implicit prelude. Dependency safety `CHORD-MODE-01` will reject a freestanding
project depending on a `.hlib` that imports `std`; hosted applications may
depend on freestanding libraries because `std.hlib` is a superset of
`core.hlib`.

- **Separated `chord audit` (§19.8.10):** reads the `AUDIT` section of each
  `.hlib` and reports three buckets separately:

  ```text
  $ chord audit
  app (src/)          0 unchecked sites
  deps (3 packages)   4 unchecked sites (only in: sqlite_bind)
  std (<toolchain>)   86 unchecked sites (hidden; pass --include-std to list)
  ```

- **`chord.lock` audit diffing:** every dependency entry stores both its
  source hash and its `AUDIT` hash. If an update changes a library's
  `unchecked` surface, `chord update` flags the exact added or modified
  reasons before finalizing.
- **No arbitrary build scripts:** declarative C FFI under `[native]` means
  `chord check` and `chord build` never execute hidden third-party scripts.

---

## 6. `chord` CLI

Mirrors §19.5's minimal CLI style and forwards compiler flags (`--emit=c`,
`--emit=llvm`, `-O3`, `--deny-unchecked`, `-j<N>`, `--format=json`):

| Command | Purpose |
|---|---|
| `chord new <dir>` / `--lib` | Create a new binary or `.hlib` library project |
| `chord build` / `run` / `check` | Resolve `chord.lock`, build or reuse cached `.hlib`s, link and run |
| `chord test` | Run unit and `tests/` integration suites |
| `chord add <pkg>` / `remove` / `update` | Manage dependencies in `chord.toml` + `chord.lock` (shows each package's `unchecked` count) |
| `chord audit` | Audit `unchecked` sites split across app, third-party deps and `std` |
| `chord pack` | Produce a deterministic `.hlib` or source archive for publishing |
| `chord install` | Build a release binary and install it to `~/.harmony/bin/` |
| `chord toolchain list \| install <ver>` | Manage pinned compiler + `std.hlib` toolchains in `~/.harmony/toolchains/` |
| `chord cache gc` | Prune unused entries from `~/.harmony/cache/` |

---

## 7. What must land before this is real

1. **Parser/loader:** unquoted `path` imports, `as` aliases, and the two
   `NAME-04` hints above; keep quoted imports byte-compatible.
2. **`.hlib` reader/writer:** deterministic sections, ABI tag, `AUDIT`
   extraction; the same loader for `std` and third-party packages.
3. **Toolchain layout:** versioned `~/.harmony/toolchains/<ver>/` with
   `std.hlib` + `src/` + `data/`, and `chord toolchain` management.
4. **Resolver + lockfile:** registry fetch, SHA-256 pinning, `chord.lock`
   audit hashes, `chord update` diffing.
5. **Safety policy:** `deny_unchecked` / `allow_unchecked_deps` enforcement
   across the `AUDIT` sections, with the three audit buckets.
6. **Caching:** the `cache_key` above, atomic renames, `cache gc`.
7. **Tests:** parser/loader accept/reject cases for both import kinds, `.hlib`
   round-trips, ABI mismatch, audit policy (allowed vs. denied dependency),
   cache hit/miss determinism, and a fresh-project `chord new` → `build` →
   `run` → `test` → `pack` flow.

Until item 1 lands, `harmony` continues to reject unquoted imports with a
`SYN-05`/`NAME-04` diagnostic; no `.hlib` is read by the compiler. The
roadmap lives in `roadmap/chord`.
