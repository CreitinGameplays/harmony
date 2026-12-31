# Harmony language
File Extension: .harmony (default), .hr (secondary)

# The "Never Forget" Rule
- Always ensure that you are following all the instructions in this file correctly.

# Project Rules
- Read the project layout first.
- **Never** hardcode host/user home filepaths in the source code. Repo should work in any machine.
- **Read important parts of the harmony.md docs (but not everything at once)**.
- **Never** hardcode "/opencode/" in any part of the source code.
- **Final `harmony` and its future compiler updates will use Semantic Versioning 2.0.0 (and all of its rules) and**
  **Rolling Support only!**
  MAJOR = breaking API changes (like major refactor/rewrites...).
  MINOR = improvements, small additions, backwards compatible (e.g, `1.8` still must compile `1.0`/`1.1` era-code).
  PATCH = bug fixes.
  Root dir `VERSION` file must be auto re-generated: `MAJOR.MINOR.PATCH-dev/beta/stable.number+<short-commit-sha>`.
  Example: `1.0.0-dev.1+130fa507`. Tag names should be as follows (just an example): `1.0.0`, `1.1.2`, `2.0.4`, and so on.
  `1.0` will only come once the final `harmony` language is fully implemented.
- We are only going to release tags now, no new branches.
- Make sure `VERSION` is always up-to-date.
- Compiler quirks should also be fixed if found.
- The latest compiler release will always be the next seed.
- Use c2x-seed to write the harmony language:
  harmony-base: basic implementation with few features, written in c2x-seed.
  harmony: full rewrite in harmony-base itself.
  Milestone: harmony is byte deterministic.
- Fix any c2x-seed bug if you find any there (don't suppress).
- Remove the `.gitkeep` file(s) once the target dir has real content(s).
- Keep source code files and subdirs well organized.
- Temp files must go outside repo dir (use `/tmp` instead).
- Always add a "// TODO" comment with a short description in the code when something is not 100% implemented. Remove when done.
- Also fix any other bug before reporting success.
- *PRIORITIZE writing LLVM backend!! C backend comes later*
- *PREFER things to be auto resizable when possible instead of a fixed value!*
- **Both `harmony-base` and final `harmony` language should do in-memory**
  **LLVM IR compilation instead of writing .ll temp files to disk by default.**
- **What the final `harmony` language should have/support early:**
  **1. LLVM IR integrated directly into the compiler binary.**
  **2. Support to multi-core compilation by default.**
  **3. Be freestanding capable (defines custom _start entry with extern and only core lib support).**
- **`harmony-base` must be as optimized as possible for single-core comp.,**
  **and final language should prioritize multi-core optimizations.**
- If the information in the documentation contradicts the actual implementation, reconsider and **choose the safer long-term option** (updating either the code or the documentation).
- Split big source files into smaller, organized files (they can be inside subdirs in the source 
  code for better organization) instead of huge single files (only exception is c2x-seed src).
- **Always add new or update the todo.md, roadmap/* and docs/*.md if some info got stale, this includes updating harmony language reference/keywords!**
- Use makefile to build harmony lang. build.sh builds the c2x-seed, which is written in assembly.
- **Always make or update tests for any new implementation/feature, code fixes,**
  **as well as fuzzing/aggressive and more importantly, error-handling tests, put them all to make test!**
- **Critical: it's very important to have as many edge cases/error tests as possible here! Never forget it.**
- **Critical: You must ALWAYS** use your **edit tool** to edit source files *instead of shell scripts (including python)*.
- Always measure the speed of your manual shell fuzz tests.
- Never guess at bugs (harmony/c2x-seed), always reproduce:
  use any available debugger in the system (such as gdb, valgrind, strace, etc) to find the bug and fix them.
- NEVER workaround a fix on harmony-base source code to hide a genuine bug in c2x-seed.
- Always run final `make test` before commiting/completion, but only if you modify source code.
  Docs-only changes don't need to run `make test`.
- `harmony-base` is freestanding, it's the core. It should not include any stdlib 
  (see harmony.md §19.8). The full-featured compiler (with stdlib and all other features)
  will be the `harmony`, written in `harmony-base` itself. `harmony-base` should only include the bare minimum needed for a `harmony` rewrite.
- Harmony standard lib code for final language should be written in `library/`.
  in error-handling directory in `tests` to verify if compiler is handling it well.
- Use `make` with `-j$(nproc)` arg to use all cores when compiling.
- Also keep compilation warning-free.
- **Do NOT** hardcode harmony.md docs sections (§) in source code, not even in the reports (only in code comments they are allowed).
- Try to avoid hardcoding anything that assumes a single platform (for example, code within a library that only works on Linux and causes issues on Windows/macOS).
- All risks are accepted.
- There are zero time constraints.
- Always add helpful comments in the code.
- Always use `-s` arg when using `git commit`.
- If a bug happens on c2x-seed during harmony implementation, pause it and only focus on fixing c2x-seed.
  When fixed just report final completion.
- You can write .harmony files in tests dir to test more complex code.
- You'll use `import`s for final harmony language.
- proposed layout for the final `harmony` language (to feel more organized and clean):
```
harmony/... <- (*.hr) the real core of the language. No std library features here.
├── lexer/...
├── parser/...
├── ast/...
├── cache/... <- Cache related code.
├── codegen/... <- Backend (LLVM IR, C11...)
├── ir/... <- CFG IR
├── sema/... <- Semantic analysis
├── borrowck/... <- Borrow checker
├── driver/... <- CLI
└── main.hr
library/
├── core/... <- (*.hr) allowed to use with freestanding (e.g primitive types, slices, iterators... no allocator).
├── alloc/... <- (*.hr) allocator hook.
├── std/... (HashMap/io/fs/net...) <- (*.hr) the full standard library, needs the OS.
├── runtime/... <- the freestanding runtime and host/LLVM-C shims linked into compilers.
└── (others...)
bootstrap/ <- the stage 0 compilers.
├── c2x-seed/...
└── harmony-base/...
chord/... <- A future package manager/build tool
tests/... <- the current tests
roadmap/... <- the language roadmap
docs/... <- language documentations
(others remain the same)
```

Proposed `library/` Tree:
```
library/
├── core/                         ← freestanding, 0 allocations, 0 OS calls (`core.hlib`)
│   ├── prelude.hr                ← Maybe, Outcome, Ordering, trap/assert/unreachable, core macros
│   ├── mem.hr                    ← drop, leak, swap, replace, sizeof/align helpers
│   ├── raw.hr                    ← Raw::null, is_null, plus, minus, read, write, reinterpret
│   ├── num.hr                    ← try_*/wrap_*/sat_* ops, narrow/wrap/sat/approx, MIN/MAX
│   ├── cmp.hr                    ← min, max, clamp, Ordering
│   ├── char.hr                   ← from_code, ASCII/Unicode classification & case
│   ├── str.hr                    ← UTF-8 validation, chars(), bytes(), find, split, char-boundary checks
│   ├── slice.hr                  ← &[T] / &[T; _, ...] helpers, Iter/IterMut, split_at_mut, sort_by
│   ├── range.hr                  ← Range, RangeInclusive (`a..b`, `a..=b` lowering targets)
│   ├── fmt.hr                    ← Formatter, show() protocol, number/float-to-text (§19.8.6)
│   ├── trap.hr                   ← trap, assert, unreachable, custom `on_trap` hook (§19.8.4)
│   └── macros.hr                 ← core `#` macros (`#or_else`, `#all_true`, `#debug_assert`, etc.)
│
├── alloc/                        ← requires allocator, still 0 OS/files/threads (`alloc.hlib`)
│   ├── alloc.hr                  ← alloc<T>, dealloc, OOM trap policy (`T-OOM`)
│   ├── heap.hr                   ← Heap<T>, cleanup, into_raw, from_raw
│   ├── vec.hr                    ← Vec<T>, Drain, `#vec(...)` macro
│   ├── string.hr                 ← String (UTF-8 wrapper over Vec<u8>), .own(), push_str, clone
│   ├── shared.hr                 ← (moved from std/) Shared<T>, Weak<T> (only needs alloc, not OS)
│   ├── collections/
│   │   ├── hashmap.hr            ← HashMap<K, V>, HashSet<T>
│   │   ├── deque.hr              ← Deque<T> (ring buffer)
│   │   └── btree.hr              ← ordered map/set (optional, post-v1)
│   └── nd.hr                     ← NdVec (contiguous dynamic 2D/3D/4D/5D... arrays)
│
├── runtime/                      ← freestanding C/startup + host ABI glue (`rt.o` / `rt.bc`)
│   ├── rt.c                      ← allocator wrappers, lc_trap, T-STACK guard, memset/memcpy/memmove
│   ├── hostmain.c                ← OS entry, argv setup, calling `main`, exit status forwarding
│   ├── llvmc.c                   ← libLLVM C-API wrapper shim (for compiler/tooling)
│   └── rt_freestanding.c         ← minimal trap/mem stubs for bare-metal targets (future)
│
└── std/                          ← hosted OS layer (`std.hlib`, re-exports core + alloc)
    ├── sys.hr                    ← (existing) raw syscalls / libc bindings, exit()
    ├── thread.hr                 ← (existing) spawn, Thread::join/detach, Share<T>, ThreadArg
    ├── sync.hr                   ← Mutex<T>, RwLock<T>, Condvar, Channel<T>, Atomics (over futex hooks)
    ├── io.hr                     ← IoError, stdin/stdout/stderr, read_line, print/println/eprintln
    ├── fs.hr                     ← File (with `cleanup`), read_to_string, write, metadata, read_dir
    ├── path.hr                   ← PathBuf / Path normalization, stem, extension, join
    ├── env.hr                    ← args() -> Vec<String>, var(), current_dir()
    ├── process.hr                ← Command builder, spawn/wait/pipe (needed to build `chord` in Harmony!)
    ├── time.hr                   ← Instant, Duration, sleep(), monotonic/wall clocks
    ├── math.hr                   ← sqrt, sin, cos, pow, floor, etc. (safe wrappers over libm)
    ├── rand.hr                   ← PRNG + OS entropy (getrandom)
    └── net.hr                    ← basic TcpListener, TcpStream, UdpSocket, IpAddr
```
