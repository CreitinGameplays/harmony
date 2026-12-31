# Freestanding Harmony (bare metal)

Harmony can build programs with no operating system, no `libc`, no heap, and
no hosted runtime. The normal checks — ownership, borrowing, `life`, exhaustive
`switch`, bounds checks, overflow/div0/shift traps, macros, and `#write`
formatting — remain active.

## Build modes

| Mode | Compiler flags | Linked libraries | Runtime included | Typical use |
|---|---|---|---|---|
| **Hosted** *(default)* | none | `core` + `alloc` + std prelude | hosted `rt.c` (portable core + platform backend) + `hostmain` + libc | CLI tools, servers, apps |
| **Freestanding** | `--freestanding` | core prelude only | `rt_freestanding.c` (four memory builtins) | kernels, bootloaders, MCUs |
| **Freestanding + heap** | `--freestanding --with-alloc` | core + allocation | `rt_freestanding.c` only | kernels/embedded with a custom allocator |
| **No-core** | `--no-core` | none | none | boot stubs and writing core itself |

`library/core` is the allocation-free, OS-free foundation and can be used in
freestanding builds: `prelude`, `mem`, `raw`, `num`, `cmp`, `char`, `str`,
`slice`, `range`, `fmt`, `fmt_debug`, `macros`, and `trap`. Owned `String` and
`Vec` live under `library/alloc`; imported diagnostics rendering lives in
`library/alloc/diagfmt`. No imports of `alloc` or `std` are needed for the
core surface itself.

Hosted OS access is routed through the portable `lc_os_*` runtime adapter so
common library code never hardcodes a platform: the Linux x86-64 syscall,
signal, thread, and entry-point implementation lives in
`library/runtime/rt_linux_x86_64.c`. `--freestanding` links
`library/runtime/rt_freestanding.c` (unless `--no-rt-mem`) instead of the
hosted runtime.

- `--freestanding` disables the hosted prelude: `#print`/`#println`/
  `#eprint`/`#eprintln`/`#format` are not implicitly available. Core
  `#write`/`#writeln` still work, and `trap::TrapCode`/`trap::Location` are
  preloaded for the trap hook. The four-memory-builtin runtime is
  `library/runtime/rt_freestanding.c`: exactly `memset`, `memcpy`, `memmove`,
  and `memcmp`; pass `--no-rt-mem` if your own environment provides them.
- `--no-core` disables the implicit prelude completely (for example `Maybe`
  and `Outcome` are no longer in scope). It implies `--freestanding`.
- `--with-alloc` enables `Heap<T>`/`alloc`/`dealloc` and restored `#format`
  in freestanding mode. Calling `heap`/`alloc` without it is `ALLOC-01`.
- `--target=<triple>` selects the target (`x86_64-none`, `aarch64-none`,
  `riscv64-none`, `wasm32-none`, `thumbv7em-none-eabihf`, or a full clang
  triple). `--entry=<sym>` changes the ELF entry symbol (default `_start`).
- `--linker-script=<file.ld>` passes a linker script. `--link-obj=<file.o>`
  links one extra native object (a transitional hook until `chord`'s
  declarative `[native]` section handles assembly/C glue).
- `--trap-locs=full|minimal|none` controls the `Location` data carried by the
  trap bridge: `full` includes the source path table, `minimal` omits file
  names while keeping line/column, and `none` stores zero line/column and no
  source path strings in `.rodata`. Runtime checks remain active in all modes.

## Required hooks

### `on_trap`

A freestanding program defines one function returning `never`. Its types come
from the preloaded `trap` module:

```c
export fn on_trap(code: trap::TrapCode, loc: trap::Location) -> never {
    // write to UART/VGA, reset, or halt
    while (true) { }
}
```

`TrapCode` has `Index`, `Slice`, `Overflow`, `Div0`, `Shift`, `Oom`, `Stack`,
`Assert`, `Expect`, `User`, and `Unreachable`, with a `code.name()` method.
`Location` is `{ file: &str; line: u32; col: u32; }`. Missing or malformed
`on_trap` is a compile stop (`TRAP-01`).

### Entry point

There is no `hostmain.c`, argv setup, or OS exit code. Export the entry symbol
directly (default `_start`):

```c
export extern "C" fn _start() -> never {
    while (true) { }
}
```

`export extern "C" fn name(...) -> ... { body }` is a C-ABI definition: its
symbol is the literal name rather than a `harmony__` mangled symbol. A plain
`extern "C" fn name(...) -> ...;` remains a declaration.

### Allocator (`--with-alloc` only)

With `--with-alloc`, provide both hooks:

```c
export fn harmony_alloc(size: usize, align: usize) -> raw mut u8 {
    return Raw::null<u8>() as raw mut u8;   // null -> T-OOM trap
}
export fn harmony_dealloc(ptr: raw mut u8, size: usize, align: usize) { ... }
```

The compiler lowers `lc_alloc`/`lc_dealloc` to these hooks; a null allocation
raises `TrapCode::Oom` through `on_trap`. `Vec`, `String`, `Heap`, `Shared`,
`NdVec`, and `#format` work under this mode. `library/alloc/alloc.hr` exposes
the typed `alloc_array<T>`/`alloc_one<T>`/`alloc_bytes` and matching
deallocator wrappers; a zero count allocates nothing and is a no-op to free.
The compiler requests alignment 8 from the hook (`alloc::HOOK_ALIGN`).

## Raw MMIO: volatile intrinsics

Two raw-pointer methods in `unchecked` blocks lower to LLVM `load volatile` /
`store volatile`:

```c
let reg: raw mut u16 = 0xB8000 as raw mut u16;
reg.write_volatile(0x0F00u16 | 72u16);
let first = reg.read_volatile();
```

They are intended for memory-mapped UARTs, VGA text memory, and device
registers. Port I/O (`in`/`out`), `hlt`, and similar instructions still belong
in a small native `.S`/`.c` file exposed through `extern "C" fn` — in this
stage use `--link-obj=<object>`, and `chord`'s `[native]` section will own
that glue later.

## Compiler-emitted trap bridge

In freestanding mode the compiler emits LLVM definitions for the same `lc_*`
hooks hosted code uses (`lc_trap`, `lc_check_index`, `lc_check_nd`,
`lc_check_slice`, `lc_check_boundary`, `lc_slice_eq`, `lc_trap_msg`,
`lc_assert`, `lc_unreachable`, `lc_exit`, and the allocator hooks). Those
definitions forward traps to the user's `on_trap` and never reference the
hosted `rt.c`. This keeps one lowering path for both modes without linking a
hosted runtime.

## Working test: minimal x86-64 kernel with VGA and serial

`tests/kernel-x86_64/` is an executable end-to-end example:

- `boot.S` — multiboot1 header, identity page tables, 32→64-bit long-mode
  switch, call `kernel_main`.
- `native.c` — COM1 serial (`inb`/`outb`) and `hlt`.
- `kernel.harmony` — writes a banner through volatile VGA writes, reads the
  first cell back, prints `serial ok` / `vga ok` to COM1, and halts.
- `kernel.ld` — places `.multiboot` first and lays the image out at 1 MiB.
- `run.sh` — builds with `harmony build --freestanding --target=x86_64-none
  --linker-script=... --link-obj=...`, wraps the ELF64 sections as ELF32 for
  QEMU's multiboot loader, boots under `qemu-system-x86_64`, and checks the
  serial transcript.

Run it from the repository root:

```sh
bash tests/kernel-x86_64/run.sh
```

## `chord` integration (future)

`chord.toml` will express the same modes and flags declaratively:

```toml
[package]
name = "my_kernel"
version = "0.1.0"
mode = "freestanding"          # hosted | freestanding
# alloc = true                 # same as --with-alloc

[build]
target = "x86_64-none"
entry = "_start"
linker_script = "kernel.ld"
trap_locs = "full"             # full | minimal | none

[native]
asm_sources = ["boot/entry.S"]
c_sources = ["native.c"]
```

The `.hlib` split (`core.hlib`, `alloc.hlib`, `std.hlib`) and dependency safety
diagnostic `CHORD-MODE-01` (a freestanding project cannot depend on a library
that imports `std`) are documented in `docs/chord.md`. The `chord` binary and
manifest parser remain future work; the compiler flags above are the current
implemented surface, and `--link-obj` is the transitional native-glue hook.
