// Harmony runtime (docs/harmony.md §14, §19.4).
//
// This is LIBRARY code, not compiler code (the split rule, §19.8.4): the
// compiler only emits calls to these hooks. It is freestanding — no libc —
// so it works with `-nostdlib -static`.
//
// PORTABLE CORE. Nothing in this file issues an OS syscall directly. Every
// OS service goes through the small `lc_os_*` adapter below; a platform
// backend implements those hooks and is included at the bottom of this file.
// Today the only backend is `rt_linux_x86_64.c`; Windows/macOS get support by
// adding a backend file with the same ABI rather than editing portable code
// or the common Harmony library.
//
// What lives here:
//   memory builtins   the standard freestanding memset/memcpy/memmove/memcmp
//   output buffer     shared by traps and the lc_set_fd/lc_flush hooks
//   traps             lc_trap/lc_check_*/lc_trap_msg/lc_assert/... (§14)
//   allocator         bump allocator over OS-mapped pages (page hook below)
//   args/env          argv/envp captured at entry (§15.6)
//   host startup      lc_host_init for C-runtime-linked builds
//
// The platform backend provides:
//   lc_os_*           read/write/open/close/unlink, cwd, temp dir, terminal,
//                     cpu/memory queries, program lookup, env, host triple,
//                     fork/spawn/wait/exit, retry classification
//   lc_platform_*     page mapping and stack-guard installation
//   lc_thread_*       native threads (join/detach/yield)
//   lc_syscall3/4     raw syscall FFI hooks (POSIX backend only)
//   _start/lc_start   ABI entry point and initial stack capture
//
// Everything is deterministic and allocation-free on the hot path.

// Portable fixed widths: C `long` is 32-bit on LLP64 Windows, so cross-ABI
// hooks use explicitly 64-bit types. `usize_t` matches a Harmony `usize`.
typedef __SIZE_TYPE__ usize_t;
typedef __INT64_TYPE__ lc_i64;

// Portable file-open flags shared with `library/std/sys.hr`. A backend maps
// these to its native flags (Linux O_*, Windows CreateFile dispositions, ...).
#define LC_OPEN_READ   1
#define LC_OPEN_WRITE  2
#define LC_OPEN_CREATE 4
#define LC_OPEN_TRUNC  8
#define LC_OPEN_APPEND 16

// ---------------------------------------------------------------------------
// Portable OS adapter ABI. Implemented by the platform backend.
// ---------------------------------------------------------------------------
lc_i64 lc_os_read(lc_i64 fd, void *buf, lc_i64 n);
lc_i64 lc_os_write(lc_i64 fd, const void *buf, lc_i64 n);
lc_i64 lc_os_open(const char *path, lc_i64 flags, lc_i64 mode);
lc_i64 lc_os_close(lc_i64 fd);
lc_i64 lc_os_unlink(const char *path);
lc_i64 lc_os_is_terminal(lc_i64 fd);
lc_i64 lc_os_getcwd(char *buf, lc_i64 cap);
lc_i64 lc_os_getpid(void);
lc_i64 lc_os_cpu_count(void);
lc_i64 lc_os_available_memory_mb(void);
lc_i64 lc_os_temp_dir(char *buf, lc_i64 cap);
lc_i64 lc_os_path_separator(void);
lc_i64 lc_os_find_program(const char *name, char *out, lc_i64 cap);
lc_i64 lc_os_getenv(const char *name, char *out, lc_i64 cap);
lc_i64 lc_os_host_triple(char *buf, lc_i64 cap);
lc_i64 lc_os_error_is_retry(lc_i64 rc);
lc_i64 lc_os_fork(void);
lc_i64 lc_os_spawn(const char *path, char *const *argv, const char *input,
                   lc_i64 input_len, const char *stderr_path);
lc_i64 lc_os_wait(lc_i64 pid);
void   lc_os_exit(lc_i64 code);

// Platform primitives used by the portable allocator and startup.
void *lc_platform_map_pages(usize_t n);
void  lc_platform_unmap_pages(void *p, usize_t n);
void  lc_platform_install_stack_guard(void);

// ---------------------------------------------------------------------------
// Freestanding memory builtins.
//
// clang's optimizer is free to lower a large aggregate initialization or copy
// into a `memset`/`memcpy`/`memmove` libcall, and under `-ffreestanding
// -nostdlib` there is no libc to resolve them. Providing them here keeps the
// runtime self-contained (docs/harmony.md §19.8.4): the compiler emits the
// stores, clang may fold them into a call, and this is the body.
//
// The names are the standard ones so clang recognizes them as the builtins it
// wants to call (a `#define memset ...` would stop the recognition). They are
// defined only if not already provided, so linking a real libc later still
// works.
// ---------------------------------------------------------------------------
void *memset(void *dst, int c, usize_t n) {
    unsigned char *p = (unsigned char *) dst;
    unsigned char b = (unsigned char) c;
    usize_t i;
    for (i = 0; i < n; i++) { p[i] = b; }
    return dst;
}

void *memcpy(void *dst, const void *src, usize_t n) {
    unsigned char *d = (unsigned char *) dst;
    const unsigned char *s = (const unsigned char *) src;
    usize_t i;
    for (i = 0; i < n; i++) { d[i] = s[i]; }
    return dst;
}

void *memmove(void *dst, const void *src, usize_t n) {
    unsigned char *d = (unsigned char *) dst;
    const unsigned char *s = (const unsigned char *) src;
    if (d == s || n == 0) { return dst; }
    if (d < s) {
        usize_t i;
        for (i = 0; i < n; i++) { d[i] = s[i]; }
    } else {
        usize_t i = n;
        while (i > 0) { i--; d[i] = s[i]; }
    }
    return dst;
}

int memcmp(const void *a, const void *b, usize_t n) {
    const unsigned char *x = (const unsigned char *) a;
    const unsigned char *y = (const unsigned char *) b;
    usize_t i;
    for (i = 0; i < n; i++) {
        if (x[i] != y[i]) { return (int) x[i] - (int) y[i]; }
    }
    return 0;
}

// `__bzero` is an older spelling some clang releases still emit.
void __bzero(void *dst, usize_t n) { (void) memset(dst, 0, n); }

// ---------------------------------------------------------------------------
// Output. Buffered so a sequence of writes costs one OS call. The target
// stream is switchable so `println` (stdout) and `eprintln` / trap messages
// (stderr) share the same buffer (§15.1). Stream 0/1/2 are the portable
// process streams, not necessarily POSIX descriptors.
// ---------------------------------------------------------------------------
static char out_buf[4096];
static usize_t out_len;
static lc_i64 out_fd = 2;      // traps and diagnostics default to stderr

static void out_flush(void) {
    if (out_len > 0) {
        lc_os_write(out_fd, out_buf, (lc_i64) out_len);
        out_len = 0;
    }
}

static void out_char(char c) {
    if (out_len == sizeof(out_buf)) { out_flush(); }
    out_buf[out_len++] = c;
}

static void out_str(const char *s) {
    while (*s) { out_char(*s++); }
}

static void out_uint(usize_t v) {
    char tmp[24];
    int n = 0;
    if (v == 0) { out_char('0'); return; }
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    while (n > 0) { out_char(tmp[--n]); }
}

static void out_int(lc_i64 v) {
    if (v < 0) { out_char('-'); out_uint((usize_t)(-v)); return; }
    out_uint((usize_t) v);
}

// ---------------------------------------------------------------------------
// Raw output hooks. Trap reporting and host-side flush still use this buffered
// writer; formatting and output macros live in `library/core/fmt*.hr` and
// `library/std/io.hr`, which call the ordinary write hook.
// ---------------------------------------------------------------------------
void lc_set_fd(lc_i64 fd) { out_flush(); out_fd = fd; }
void lc_flush(void) { out_flush(); }

// ---------------------------------------------------------------------------
// Traps (§14.1). The compiler passes a numeric trap code and the source
// location (file index + line + col), packed as small integers so no string
// formatting is needed in the emitted code.
// ---------------------------------------------------------------------------
// Trap codes, mirrored from docs/harmony.md §14.1.
#define T_INDEX      1
#define T_SLICE      2
#define T_OVERFLOW   3
#define T_DIV0       4
#define T_SHIFT      5
#define T_OOM        6
#define T_STACK      7
#define T_ASSERT     8
#define T_EXPECT     9
#define T_USER      10
#define T_UNREACHABLE 11

static const char *trap_name(lc_i64 code) {
    switch (code) {
        case T_INDEX:       return "T-INDEX";
        case T_SLICE:       return "T-SLICE";
        case T_OVERFLOW:    return "T-OVERFLOW";
        case T_DIV0:        return "T-DIV0";
        case T_SHIFT:       return "T-SHIFT";
        case T_OOM:         return "T-OOM";
        case T_STACK:       return "T-STACK";
        case T_ASSERT:      return "T-ASSERT";
        case T_EXPECT:      return "T-EXPECT";
        case T_USER:        return "T-USER";
        case T_UNREACHABLE: return "T-UNREACHABLE";
        default:            return "T-?";
    }
}

static const char *trap_msg(lc_i64 code) {
    switch (code) {
        case T_INDEX:       return "index out of range";
        case T_SLICE:       return "invalid slice range";
        case T_OVERFLOW:    return "integer overflow";
        case T_DIV0:        return "division by zero";
        case T_SHIFT:       return "shift amount out of range";
        case T_OOM:         return "allocation failed";
        case T_STACK:       return "stack exhausted";
        case T_ASSERT:      return "assertion failed";
        case T_EXPECT:      return "unexpected Empty / Bad";
        case T_USER:        return "trap";
        case T_UNREACHABLE: return "reached unreachable()";
        default:            return "trap";
    }
}

// lc_trap(code, line, col, detail, file) — noreturn.
void lc_trap(lc_i64 code, lc_i64 line, lc_i64 col, lc_i64 detail, lc_i64 file) {
    (void) file;
    // A trap always reports on stderr, whatever stream a prior `print` left set.
    out_flush();
    out_fd = 2;
    out_str("TRAP  ");
    out_str(trap_name(code));
    out_str("  ");
    out_str(trap_msg(code));
    if (detail != 0) {
        out_str(" (");
        out_int(detail);
        out_str(")");
    }
    if (line > 0) {
        out_str("  at line ");
        out_int(line);
        out_str(":");
        out_int(col);
    }
    out_char('\n');
    out_flush();
    lc_os_exit(70);   // §14.3: trap exit status, process-wide
    for (;;) { }
}

// lc_check_index(i, n, line, col, file) — trap if i is out of [0, n).
void lc_check_index(lc_i64 i, lc_i64 n, lc_i64 line, lc_i64 col, lc_i64 file) {
    if (i < 0 || i >= n) {
        lc_trap(T_INDEX, line, col, i, file);
    }
}

// lc_check_nd(i, n, axis, line, col) — per-axis check for N-D indexing. The
// message names the axis and its length so a multi-index mistake points at
// the failing dimension, not just a flattened offset.
void lc_check_nd(lc_i64 i, lc_i64 n, lc_i64 axis, lc_i64 line, lc_i64 col,
                 lc_i64 file) {
    (void) file;
    if (i < 0 || i >= n) {
        out_flush();
        out_fd = 2;
        out_str("TRAP  T-INDEX  index out of range (axis ");
        out_int(axis);
        out_str(": index ");
        out_int(i);
        out_str(", length ");
        out_int(n);
        out_str(")");
        if (line > 0) {
            out_str("  at line ");
            out_int(line);
            out_str(":");
            out_int(col);
        }
        out_char('\n');
        out_flush();
        lc_os_exit(70);
        for (;;) { }
    }
}

// ---------------------------------------------------------------------------
// Prelude traps (§15.1): trap(msg), assert(cond[, msg]), unreachable(), exit().
// These are the compiler-recognized builtins the self-hosted rewrite needs to
// report compiler errors and stop. A user message (when present) replaces the
// generic trap text; the code and location still print (§14.2).
// ---------------------------------------------------------------------------
static void out_user_msg(const char *p, lc_i64 n) {
    lc_i64 i;
    out_fd = 2;
    for (i = 0; i < n; i++) { out_char(p[i]); }
}

// lc_trap_msg(ptr, len, line, col, file) — T-USER with the user's message.
void lc_trap_msg(const char *p, lc_i64 n, lc_i64 line, lc_i64 col, lc_i64 file) {
    (void) file;
    out_flush();
    out_fd = 2;
    out_str("TRAP  T-USER  ");
    out_user_msg(p, n);
    if (line > 0) {
        out_str("  at line ");
        out_int(line);
        out_str(":");
        out_int(col);
    }
    out_char('\n');
    out_flush();
    lc_os_exit(70);
    for (;;) { }
}

// lc_assert(cond, ptr, len, line, col) — T-ASSERT when cond is false. A zero
// length means the one-argument `assert(cond)` form (generic message).
void lc_assert(lc_i64 cond, const char *p, lc_i64 n, lc_i64 line, lc_i64 col,
               lc_i64 file) {
    (void) file;
    if (cond) { return; }
    out_flush();
    out_fd = 2;
    out_str("TRAP  T-ASSERT  ");
    if (n > 0) { out_user_msg(p, n); } else { out_str("assertion failed"); }
    if (line > 0) {
        out_str("  at line ");
        out_int(line);
        out_str(":");
        out_int(col);
    }
    out_char('\n');
    out_flush();
    lc_os_exit(70);
    for (;;) { }
}

// lc_unreachable(line, col, file) — T-UNREACHABLE, the `unreachable()` builtin.
void lc_unreachable(lc_i64 line, lc_i64 col, lc_i64 file) {
    lc_trap(T_UNREACHABLE, line, col, 0, file);
}

// lc_exit(code) — flush and stop with the given status (§14.3). No hooks run.
void lc_exit(lc_i64 code) {
    out_flush();
    lc_os_exit(code & 0xff);
    for (;;) { }
}

// lc_check_slice(lo, hi, len, line, col, file) — trap unless the half-open range
// [lo, hi) fits inside [0, len). Guards `&a[1..3]` (§5.2, T-SLICE).
void lc_check_slice(lc_i64 lo, lc_i64 hi, lc_i64 len, lc_i64 line, lc_i64 col,
                    lc_i64 file) {
    if (lo < 0 || hi < lo || hi > len) {
        lc_trap(T_SLICE, line, col, lo, file);
    }
}

// lc_check_boundary(ptr, len, idx, line, col) — trap unless `idx` sits on a
// UTF-8 character boundary of the `&str` at (ptr, len) (§5.2: a `&s[lo..hi]`
// slice must not split a code point). `idx == len` is the end and is valid;
// otherwise the byte at `idx` must not be a continuation byte (`10xxxxxx`).
void lc_check_boundary(const char *ptr, lc_i64 len, lc_i64 idx, lc_i64 line,
                       lc_i64 col, lc_i64 file) {
    if (idx < 0 || idx > len) {
        lc_trap(T_SLICE, line, col, idx, file);
    }
    if (idx == len) { return; }
    if ((((unsigned char) ptr[idx]) & 0xC0) == 0x80) {
        lc_trap(T_SLICE, line, col, idx, file);
    }
}

// lc_slice_eq(a_ptr, a_len, b_ptr, b_len) — element-wise byte equality of two
// (pointer, length) pairs (§7.4: `==` on slices/`&str` compares the contents,
// not the pair addresses). Returns 1 when equal, 0 otherwise.
lc_i64 lc_slice_eq(const void *a_ptr, lc_i64 a_len, const void *b_ptr,
                   lc_i64 b_len) {
    lc_i64 i;
    const unsigned char *a;
    const unsigned char *b;
    if (a_len != b_len) { return 0; }
    a = (const unsigned char *) a_ptr;
    b = (const unsigned char *) b_ptr;
    for (i = 0; i < a_len; i++) {
        if (a[i] != b[i]) { return 0; }
    }
    return 1;
}

// ---------------------------------------------------------------------------
// Allocation (§12, §19.8.4). A bump allocator over OS-mapped pages: fast, and
// enough for M1. A real `dealloc` arrives with the std module (v1 frees
// through drop glue; the OS reclaims the rest).
// ---------------------------------------------------------------------------
static char *heap_base;
static usize_t heap_used;
static usize_t heap_cap;

// The bump allocator's cursor is process-wide, so spawned threads need a
// lock (§20.3 item 4). A tiny atomic spinlock keeps the runtime freestanding;
// the only thing it protects is the three words above. `lc_trap` on OOM is
// safe under the lock: it flushes output and exits the whole process.
static volatile char heap_lock = 0;

void *lc_alloc(lc_i64 n64) {
    usize_t n;
    while (__atomic_test_and_set(&heap_lock, __ATOMIC_ACQUIRE)) { }
    n = (usize_t) n64;
    // 16-byte alignment keeps every Harmony aggregate naturally aligned.
    n = (n + 15) & ~(usize_t) 15;
    if (heap_base == 0 || heap_used + n > heap_cap) {
        usize_t want = 1024 * 1024;
        if (n > want) { want = (n + 4095) & ~(usize_t) 4095; }
        void *p = lc_platform_map_pages(want);
        if (p == 0) {
            __atomic_clear(&heap_lock, __ATOMIC_RELEASE);
            lc_trap(T_OOM, 0, 0, (lc_i64) n, 0);
        }
        heap_base = (char *) p;
        heap_used = 0;
        heap_cap = want;
    }
    char *p = heap_base + heap_used;
    heap_used += n;
    __atomic_clear(&heap_lock, __ATOMIC_RELEASE);
    return p;
}

// lc_dealloc(p, n) — release `n` bytes at `p` (§13.5). The M1 allocator is a
// bump allocator, so this is a no-op (the OS reclaims everything at exit). It
// exists so `dealloc<T>(p, n)` lowers and links; a real free arrives with the
// std allocator (§19.8.4), where `drop` calls through this hook.
void lc_dealloc(void *p, lc_i64 n) {
    (void) p;
    (void) n;
}

// ---------------------------------------------------------------------------
// Process arguments (§15.6) and environment.
// ---------------------------------------------------------------------------
static long g_argc;
static char **g_argv;
static char **g_envp;

// Portable helper used by both the C-runtime path and the platform _start.
void lc_set_args(int argc, char **argv, char **envp) {
    g_argc = argc;
    g_argv = argv;
    g_envp = envp;
}

// Host-linked builds use the C runtime's `main` instead of the freestanding
// `_start`; the wrapper calls this before `harmony_main` so `args()` and the
// NO_COLOR check work without calling libc from generated code.
void lc_host_init(int argc, char **argv, char **envp) {
    lc_set_args(argc, argv, envp);
    // The freestanding path installs this in lc_start(). Host-linked programs
    // enter through the C runtime's main() instead, so install it here: without
    // it, runaway recursion segfaults instead of trapping T-STACK.
    lc_platform_install_stack_guard();
}

// Returns 1 when an environment variable is present. The driver uses this for
// NO_COLOR (§16.3); it is implemented in the runtime so compiled programs stay
// freestanding. Any value, including the empty string, counts as present.
int lc_env_has(const char *name) {
    long i;
    long n;
    char *entry;
    if (g_envp == 0 || name == 0) { return 0; }
    n = 0;
    while (name[n] != 0) { n = n + 1; }
    if (n == 0) { return 0; }
    i = 0;
    while (g_envp[i] != 0) {
        entry = g_envp[i];
        if (entry[0] == name[0]) {
            long j = 1;
            while (j < n && entry[j] == name[j]) { j = j + 1; }
            if (j == n && entry[n] == '=') { return 1; }
        }
        i = i + 1;
    }
    return 0;
}

#define LC_MAX_ARGS 4096
static struct { const char *p; long n; } g_arg_pairs[LC_MAX_ARGS];
static struct { const void *p; long n; } g_args_slice;
static int g_args_built;

// Returns a pointer to a static `&[&str]` describing the arguments (argv[0]
// is the program path). Built once. The address of the slice value is returned
// so a caller can copy the 16-byte pair out.
void *lc_args(void) {
    long i;
    long n;
    if (!g_args_built) {
        n = g_argc;
        if (n < 0) { n = 0; }
        if (n > LC_MAX_ARGS) { n = LC_MAX_ARGS; }
        i = 0;
        while (i < n) {
            const char *p = g_argv[i];
            long l = 0;
            if (p == 0) { break; }
            while (p[l] != 0) { l = l + 1; }
            g_arg_pairs[i].p = p;
            g_arg_pairs[i].n = l;
            i = i + 1;
        }
        g_args_slice.p = g_arg_pairs;
        g_args_slice.n = i;
        g_args_built = 1;
    }
    return &g_args_slice;
}

// The program's `main` is emitted by the compiler as `harmony_main`.
extern int harmony_main(void);

// ---------------------------------------------------------------------------
// Platform backend selection. The backend file is a fragment included into
// this translation unit so it can share the portable helpers above while
// owning every native syscall, entry stub, signal/exception hook, and thread
// primitive. Pick the backend by target at build time, not inside common code.
// ---------------------------------------------------------------------------
#if defined(__linux__) && defined(__x86_64__)
#include "rt_linux_x86_64.c"
// TODO: add Windows and macOS runtime backends implementing the same lc_os_*/
// lc_platform_*/lc_thread_*/entry ABI.
#else
#error "Harmony runtime: no platform backend for this target yet"
#endif
