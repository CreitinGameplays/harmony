// library/runtime/rt_linux_x86_64.c — Linux x86-64 runtime backend.
//
// This file is a fragment included by `rt.c` (the portable runtime core). It
// is the ONLY place in the runtime that knows Linux x86-64 syscall numbers,
// register conventions, signals, clone/futex, or the ELF entry-point ABI.
// A Windows/macOS backend implements the same `lc_os_*` / `lc_platform_*` /
// `lc_thread_*` / `_start` surface instead of changing `rt.c` or `std`.

// Linux x86-64 syscall numbers (the only platform this backend targets).
#define SYS_read              0
#define SYS_write             1
#define SYS_open              2
#define SYS_close             3
#define SYS_mmap              9
#define SYS_munmap            11
#define SYS_rt_sigaction      13
#define SYS_ioctl             16
#define SYS_access            21
#define SYS_sched_yield       24
#define SYS_dup2              33
#define SYS_getpid            39
#define SYS_clone             56
#define SYS_fork              57
#define SYS_execve            59
#define SYS_exit              60
#define SYS_wait4             61
#define SYS_getcwd            79
#define SYS_unlink            87
#define SYS_sysinfo           99
#define SYS_sigaltstack       131
#define SYS_futex             202
#define SYS_sched_getaffinity 204
#define SYS_exit_group        231
#define SYS_pipe2             293

// Linux open(2) flags, translated from the portable LC_OPEN_* bits above.
#define LINUX_O_WRONLY 1
#define LINUX_O_RDWR   2
#define LINUX_O_CREAT  64
#define LINUX_O_TRUNC  512
#define LINUX_O_APPEND 1024

#define LINUX_TCGETS   0x5401
#define LINUX_F_OK     0
#define LINUX_X_OK     1

// The signal we guard against, and the flag bits it needs.
#define SIGSEGV       11
#define SA_ONSTACK    0x08000000
#define SA_SIGINFO    0x00000004
#define SA_RESTORER   0x04000000
// SA_RESETHAND installs SIG_DFL again just before the handler runs, so
// returning from the handler lets the faulting instruction re-execute and die
// with a genuine SIGSEGV (the non-guard-page path below relies on this).
#define SA_RESETHAND  0x80000000
#define ALT_STACK_SIZE (64 * 1024)

// A NUL-terminated C string is the portable ABI for paths/names. Cast a
// pointer to the 64-bit syscall word without assuming `long` is 64-bit.
#define PTR(p) ((lc_i64) (usize_t) (p))

static lc_i64 sys(lc_i64 n, lc_i64 a, lc_i64 b, lc_i64 c) {
    lc_i64 ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(n), "D"(a), "S"(b), "d"(c)
                     : "rcx", "r11", "memory");
    return ret;
}

// A four-argument syscall (wait4/rt_sigaction need the fourth in r10).
static lc_i64 sys4(lc_i64 n, lc_i64 a, lc_i64 b, lc_i64 c, lc_i64 d) {
    lc_i64 ret;
    register lc_i64 r10 __asm__("r10") = d;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10)
                     : "rcx", "r11", "memory");
    return ret;
}

// mmap(NULL, len, PROT_READ|PROT_WRITE, MAP_PRIVATE|MAP_ANONYMOUS, -1, 0) —
// six arguments, so the 4th/5th/6th go in r10/r8/r9.
static lc_i64 sys_mmap(lc_i64 len) {
    lc_i64 ret;
    register lc_i64 r10 __asm__("r10") = 0x22;   // MAP_PRIVATE | MAP_ANONYMOUS
    register lc_i64 r8  __asm__("r8") = -1;      // fd
    register lc_i64 r9  __asm__("r9") = 0;       // offset
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(9), "D"(0), "S"(len), "d"(3),
                       "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}

// ---------------------------------------------------------------------------
// Platform memory / stack guard primitives.
// ---------------------------------------------------------------------------
void *lc_platform_map_pages(usize_t n) {
    lc_i64 p = sys_mmap((lc_i64) n);
    if (p < 0) { return 0; }
    return (void *) (usize_t) p;
}

void lc_platform_unmap_pages(void *p, usize_t n) {
    sys(SYS_munmap, PTR(p), (lc_i64) n, 0);
}

// ---------------------------------------------------------------------------
// Portable file / environment hooks.
// ---------------------------------------------------------------------------
lc_i64 lc_os_read(lc_i64 fd, void *buf, lc_i64 n) {
    return sys(SYS_read, fd, PTR(buf), n);
}

lc_i64 lc_os_write(lc_i64 fd, const void *buf, lc_i64 n) {
    return sys(SYS_write, fd, PTR(buf), n);
}

lc_i64 lc_os_open(const char *path, lc_i64 flags, lc_i64 mode) {
    lc_i64 f = 0;
    int rd = (int) (flags & LC_OPEN_READ);
    int wr = (int) (flags & LC_OPEN_WRITE);
    if (rd && wr) { f = LINUX_O_RDWR; }
    else if (wr) { f = LINUX_O_WRONLY; }
    if (flags & LC_OPEN_CREATE) { f |= LINUX_O_CREAT; }
    if (flags & LC_OPEN_TRUNC)  { f |= LINUX_O_TRUNC; }
    if (flags & LC_OPEN_APPEND) { f |= LINUX_O_APPEND; }
    return sys(SYS_open, PTR(path), f, mode);
}

lc_i64 lc_os_close(lc_i64 fd) {
    return sys(SYS_close, fd, 0, 0);
}

lc_i64 lc_os_unlink(const char *path) {
    return sys(SYS_unlink, PTR(path), 0, 0);
}

lc_i64 lc_os_is_terminal(lc_i64 fd) {
    unsigned char tio[64];
    lc_i64 rc = sys(SYS_ioctl, fd, LINUX_TCGETS, PTR(tio));
    return rc >= 0 ? 1 : 0;
}

lc_i64 lc_os_error_is_retry(lc_i64 rc) {
    // Linux EINTR. Other backends map their own interrupted-operation code.
    return rc == -4 ? 1 : 0;
}

lc_i64 lc_os_getpid(void) {
    return sys(SYS_getpid, 0, 0, 0);
}

lc_i64 lc_os_getcwd(char *buf, lc_i64 cap) {
    lc_i64 rc;
    if (buf == 0 || cap <= 0) { return -1; }
    rc = sys(SYS_getcwd, PTR(buf), cap, 0);
    if (rc <= 0) { return rc < 0 ? rc : -1; }
    return rc - 1;   // kernel returns length including the NUL
}

// CPU count honouring the process affinity mask, with sysinfo as fallback.
lc_i64 lc_os_cpu_count(void) {
    static unsigned char mask[65536];
    usize_t size = 128;
    while (size <= sizeof(mask)) {
        usize_t i;
        lc_i64 rc;
        for (i = 0; i < size; i++) { mask[i] = 0; }
        rc = sys(SYS_sched_getaffinity, 0, (lc_i64) size, PTR(mask));
        if (rc >= 0) {
            lc_i64 n = 0;
            for (i = 0; i < size; i++) {
                unsigned char byte = mask[i];
                int bit = 0;
                while (bit < 8) {
                    if ((byte & 1u) != 0) { n += 1; }
                    byte = (unsigned char) (byte >> 1);
                    bit += 1;
                }
            }
            return n == 0 ? 1 : n;
        }
        size = size * 2;
    }
    {
        unsigned char info[128];
        usize_t i;
        lc_i64 n;
        for (i = 0; i < sizeof(info); i++) { info[i] = 0; }
        sys(SYS_sysinfo, PTR(info), (lc_i64) sizeof(info), 0);
        n = (lc_i64) info[80] | ((lc_i64) info[81] << 8);
        return n == 0 ? 1 : n;
    }
}

// Available memory without swapping, in MiB, from /proc/meminfo (a Linux
// backend detail). Zero means unknown; callers fall back to CPU-only limits.
lc_i64 lc_os_available_memory_mb(void) {
    static char buf[8192];
    const char *key = "MemAvailable:";
    lc_i64 fd;
    lc_i64 n;
    lc_i64 i;
    lc_i64 klen = 13;
    fd = lc_os_open("/proc/meminfo", LC_OPEN_READ, 0);
    if (fd < 0) { return 0; }
    n = lc_os_read(fd, buf, (lc_i64) sizeof(buf) - 1);
    lc_os_close(fd);
    if (n <= 0) { return 0; }
    buf[n] = 0;
    for (i = 0; i + klen <= n; i++) {
        lc_i64 j = 0;
        while (j < klen && buf[i + j] == key[j]) { j += 1; }
        if (j == klen) {
            lc_i64 kb = 0;
            lc_i64 seen = 0;
            i += klen;
            while (i < n && (buf[i] == ' ' || buf[i] == '\t')) { i += 1; }
            while (i < n && buf[i] >= '0' && buf[i] <= '9') {
                kb = kb * 10 + (buf[i] - '0');
                seen = 1;
                i += 1;
            }
            if (!seen) { return 0; }
            return kb / 1024;
        }
    }
    return 0;
}

lc_i64 lc_os_path_separator(void) {
    return '/';
}

// Copies the value of environment variable `name` into `out`. Returns the
// value length, or -1 when unset or too long. A backend owns the environment
// source (the captured envp here; GetEnvironmentVariable on Windows).
lc_i64 lc_os_getenv(const char *name, char *out, lc_i64 cap) {
    lc_i64 n;
    lc_i64 i;
    if (name == 0 || out == 0 || cap <= 0) { return -1; }
    n = 0;
    while (name[n] != 0) { n += 1; }
    if (n == 0 || g_envp == 0) { return -1; }
    for (i = 0; g_envp[i] != 0; i++) {
        char *entry = g_envp[i];
        lc_i64 j = 0;
        while (j < n && entry[j] == name[j]) { j += 1; }
        if (j == n && entry[n] == '=') {
            lc_i64 m = 0;
            const char *v = entry + n + 1;
            while (v[m] != 0) { m += 1; }
            if (m >= cap) { return -1; }
            for (j = 0; j < m; j++) { out[j] = v[j]; }
            out[m] = 0;
            return m;
        }
    }
    return -1;
}

lc_i64 lc_os_temp_dir(char *buf, lc_i64 cap) {
    const char *fallback = "/tmp";
    lc_i64 n = lc_os_getenv("TMPDIR", buf, cap);
    if (n > 0) {
        if (sys(SYS_access, PTR(buf), LINUX_F_OK, 0) == 0) { return n; }
    }
    if (sys(SYS_access, PTR(fallback), LINUX_F_OK, 0) == 0) {
        lc_i64 m = 0;
        while (fallback[m] != 0) { m += 1; }
        if (m >= cap) { return -1; }
        for (n = 0; n < m; n++) { buf[n] = fallback[n]; }
        buf[m] = 0;
        return m;
    }
    if (cap >= 2) { buf[0] = '.'; buf[1] = 0; return 1; }
    return -1;
}

// Resolves an executable name against PATH. A name containing a path
// separator is returned unchanged. Returns the length written, or -1.
lc_i64 lc_os_find_program(const char *name, char *out, lc_i64 cap) {
    char path[4096];
    lc_i64 plen;
    lc_i64 i;
    lc_i64 nlen;
    if (name == 0 || out == 0 || cap <= 0) { return -1; }
    nlen = 0;
    while (name[nlen] != 0) { nlen += 1; }
    if (nlen == 0) { return -1; }
    for (i = 0; i < nlen; i++) {
        if (name[i] == '/' || name[i] == '\\') {
            if (nlen >= cap) { return -1; }
            for (i = 0; i < nlen; i++) { out[i] = name[i]; }
            out[nlen] = 0;
            return nlen;
        }
    }
    plen = lc_os_getenv("PATH", path, (lc_i64) sizeof(path));
    if (plen < 0) {
        const char *def = "/usr/local/bin:/usr/bin:/bin";
        plen = 0;
        while (def[plen] != 0) { path[plen] = def[plen]; plen += 1; }
        path[plen] = 0;
    }
    i = 0;
    while (i < plen) {
        lc_i64 start = i;
        lc_i64 dlen;
        lc_i64 k;
        lc_i64 total;
        while (i < plen && path[i] != ':') { i += 1; }
        dlen = i - start;
        if (dlen == 0) {
            if (cap > 1) { out[0] = '.'; out[1] = 0; }
            total = 1;
        } else {
            total = dlen + 1 + nlen;
            if (total >= cap) { i += 1; continue; }
            for (k = 0; k < dlen; k++) { out[k] = path[start + k]; }
            out[dlen] = '/';
            for (k = 0; k < nlen; k++) { out[dlen + 1 + k] = name[k]; }
            out[total] = 0;
        }
        if (sys(SYS_access, PTR(out), LINUX_X_OK, 0) == 0) { return total; }
        i += 1;
    }
    return -1;
}

// Host target triple for the default (no --target) codegen path. Kept in the
// backend because the OS/arch spelling is platform knowledge; the common
// library and emitter simply ask for "the host triple".
lc_i64 lc_os_host_triple(char *buf, lc_i64 cap) {
#if defined(__x86_64__) || defined(_M_X64)
    const char *arch = "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
    const char *arch = "aarch64";
#else
    const char *arch = "unknown";
#endif
#if defined(__linux__)
    const char *os = "pc-linux-gnu";
#elif defined(__APPLE__)
    const char *os = "apple-darwin";
#elif defined(_WIN32)
    const char *os = "pc-windows-msvc";
#else
    const char *os = "unknown-unknown";
#endif
    lc_i64 i = 0;
    lc_i64 j = 0;
    while (arch[i] != 0) { if (i >= cap - 1) { return -1; } buf[i] = arch[i]; i += 1; }
    if (i >= cap - 1) { return -1; }
    buf[i++] = '-';
    while (os[j] != 0) { if (i >= cap - 1) { return -1; } buf[i++] = os[j++]; }
    buf[i] = 0;
    return i;
}

// ---------------------------------------------------------------------------
// Process hooks: fork/spawn/wait/exit. POSIX-style process handles are PIDs.
// ---------------------------------------------------------------------------
lc_i64 lc_os_fork(void) {
    return sys(SYS_fork, 0, 0, 0);
}

// Starts a child with `input` on stdin and optional stderr redirection.
// argv is a NULL-terminated C pointer array; envp is inherited from startup.
lc_i64 lc_os_spawn(const char *path, char *const *argv, const char *input,
                   lc_i64 input_len, const char *stderr_path) {
    int p[2];
    lc_i64 pid;
    if (path == 0) { return -1; }
    if (sys(SYS_pipe2, PTR(p), 0, 0) < 0) { return -1; }
    pid = sys(SYS_fork, 0, 0, 0);
    if (pid < 0) {
        sys(SYS_close, (lc_i64) p[0], 0, 0);
        sys(SYS_close, (lc_i64) p[1], 0, 0);
        return -1;
    }
    if (pid == 0) {
        sys(SYS_dup2, (lc_i64) p[0], 0, 0);
        if (p[0] > 2) { sys(SYS_close, (lc_i64) p[0], 0, 0); }
        if (p[1] > 2) { sys(SYS_close, (lc_i64) p[1], 0, 0); }
        if (stderr_path != 0 && stderr_path[0] != 0) {
            lc_i64 fd = sys(SYS_open, PTR(stderr_path),
                            LINUX_O_WRONLY | LINUX_O_CREAT | LINUX_O_TRUNC, 420);
            if (fd >= 0) {
                sys(SYS_dup2, fd, 2, 0);
                if (fd > 2) { sys(SYS_close, fd, 0, 0); }
            }
        }
        sys(SYS_execve, PTR(path), PTR(argv),
            g_envp == 0 ? 0 : PTR(g_envp));
        // The provided path may be a bare name: fall back to a PATH search.
        {
            char resolved[4096];
            if (lc_os_find_program(path, resolved,
                                   (lc_i64) sizeof(resolved)) > 0) {
                sys(SYS_execve, PTR(resolved), PTR(argv),
                    g_envp == 0 ? 0 : PTR(g_envp));
            }
        }
        sys(SYS_exit, 127, 0, 0);
        for (;;) { }
    }
    sys(SYS_close, (lc_i64) p[0], 0, 0);
    {
        lc_i64 off = 0;
        while (off < input_len) {
            lc_i64 n = sys(SYS_write, (lc_i64) p[1], PTR(input + off),
                           input_len - off);
            if (n == -4) { continue; }
            if (n <= 0) { break; }
            off += n;
        }
    }
    sys(SYS_close, (lc_i64) p[1], 0, 0);
    return pid;
}

// Waits for a child and returns its status in the shell convention
// (0..255 exit code, or 128+signal), or a negative error.
lc_i64 lc_os_wait(lc_i64 pid) {
    lc_i64 status = 0;
    lc_i64 r = sys4(SYS_wait4, pid, PTR(&status), 0, 0);
    if (r < 0) { return r; }
    {
        lc_i64 sig = status & 0x7f;
        if (sig != 0) { return 128 + sig; }
        return (status >> 8) & 0xff;
    }
}

void lc_os_exit(lc_i64 code) {
    sys(SYS_exit_group, code & 0xff, 0, 0);
    for (;;) { }
}

// ---------------------------------------------------------------------------
// Threads (§20.3 item 4). Library code: the compiler emits ordinary calls.
// A thread is a CLONE_THREAD task with its own mapped stack, so no libc or
// pthread is needed and the freestanding `-nostdlib -static` link keeps
// working. The handle is the address of a control block.
// ---------------------------------------------------------------------------
struct lc_thread_ctl {
    lc_i64 (*entry)(void *);
    void *arg;
    lc_i64 ret;
    lc_i64 refs;
    int done;
    void *stack;
    lc_i64 stack_size;
};

// A three-argument syscall; the 4th (r10) is pinned to zero for FUTEX_WAIT.
static lc_i64 sys_wait_futex(volatile int *addr) {
    lc_i64 ret;
    register lc_i64 r10 __asm__("r10") = 0;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(SYS_futex), "D"(PTR(addr)), "S"(0), "d"(0),
                       "r"(r10)
                     : "rcx", "r11", "memory");
    return ret;
}

static void lc_thread_free(struct lc_thread_ctl *t, int on_own_stack) {
    if (!on_own_stack) {
        sys(SYS_munmap, PTR(t->stack), t->stack_size, 0);
    }
    sys(SYS_munmap, PTR(t), (lc_i64) sizeof(*t), 0);
}

__attribute__((used, noreturn)) static void
lc_thread_child(struct lc_thread_ctl *t) {
    t->ret = t->entry(t->arg);
    __atomic_fetch_add(&t->done, 1, __ATOMIC_RELEASE);
    sys(SYS_futex, PTR(&t->done), 1, 1);       // FUTEX_WAKE(1)
    if (__atomic_fetch_sub(&t->refs, 1, __ATOMIC_ACQ_REL) == 1) {
        lc_thread_free(t, 1);
    }
    sys(SYS_exit, 0, 0, 0);
    for (;;) { }
}

// clone(2) returns twice. In the child the kernel sets rsp to `child_sp`,
// where the parent parked the control-block pointer; a naked stub pops it
// into the first argument register and calls the C child.
__attribute__((naked)) static lc_i64
lc_clone_child(lc_i64 flags, lc_i64 child_sp,
               void *unused __attribute__((unused))) {
    __asm__ volatile(
        "mov $56, %eax\n"          // SYS_clone
        "xor %edx, %edx\n"         // parent_tid = NULL
        "xor %r10d, %r10d\n"       // child_tid  = NULL
        "xor %r8d, %r8d\n"         // tls        = NULL
        "syscall\n"
        "test %rax, %rax\n"
        "jne 1f\n"                 // parent: tid, or -errno
        "pop %rdi\n"               // child: control block from the new stack
        "xor %ebp, %ebp\n"
        "and $-16, %rsp\n"
        "call lc_thread_child\n"
        "ud2\n"
        "1: ret\n"
    );
}

// CLONE_VM | CLONE_FS | CLONE_FILES | CLONE_SIGHAND | CLONE_THREAD | CLONE_SYSVSEM.
#define CLONE_THREAD_FLAGS 0x50f00L
#define LC_THREAD_STACK_SIZE (1024L * 1024L)

lc_i64 lc_thread_spawn(void *entry, void *arg) {
    struct lc_thread_ctl *t =
        (struct lc_thread_ctl *) lc_platform_map_pages(sizeof(*t));
    void *stack;
    lc_i64 top;
    lc_i64 *slot;
    lc_i64 tid;
    if (t == 0) { return -1; }
    stack = lc_platform_map_pages(LC_THREAD_STACK_SIZE);
    if (stack == 0) {
        lc_platform_unmap_pages(t, sizeof(*t));
        return -1;
    }
    t->entry = (lc_i64 (*)(void *)) entry;
    t->arg = arg;
    t->ret = 0;
    t->refs = 2;                   // join handle + running thread
    t->done = 0;
    t->stack = stack;
    t->stack_size = LC_THREAD_STACK_SIZE;
    top = ((lc_i64) (usize_t) stack + LC_THREAD_STACK_SIZE) & ~15L;
    slot = (lc_i64 *) (usize_t) (top - 16);
    *slot = (lc_i64) (usize_t) t;
    tid = lc_clone_child(CLONE_THREAD_FLAGS, (lc_i64) (usize_t) slot, t);
    if (tid < 0) {
        lc_platform_unmap_pages(stack, LC_THREAD_STACK_SIZE);
        lc_platform_unmap_pages(t, sizeof(*t));
        return tid;
    }
    return (lc_i64) (usize_t) t;   // the handle, not the TID
}

lc_i64 lc_thread_join(lc_i64 handle) {
    struct lc_thread_ctl *t = (struct lc_thread_ctl *) (usize_t) handle;
    lc_i64 ret;
    if (handle == 0) { return 0; }
    while (__atomic_load_n(&t->done, __ATOMIC_ACQUIRE) == 0) {
        sys_wait_futex(&t->done);
    }
    ret = t->ret;
    if (__atomic_fetch_sub(&t->refs, 1, __ATOMIC_ACQ_REL) == 1) {
        lc_thread_free(t, 0);
    }
    return ret;
}

void lc_thread_detach(lc_i64 handle) {
    struct lc_thread_ctl *t = (struct lc_thread_ctl *) (usize_t) handle;
    if (handle == 0) { return; }
    if (__atomic_fetch_sub(&t->refs, 1, __ATOMIC_ACQ_REL) == 1) {
        lc_thread_free(t, 0);
    }
}

void lc_thread_yield(void) {
    sys(SYS_sched_yield, 0, 0, 0);
}

// ---------------------------------------------------------------------------
// Raw syscall FFI hooks (POSIX backend). Kept for `extern "C"` programs that
// want direct kernel access; the portable `sys.hr` facade no longer uses or
// exposes Linux syscall numbers.
// ---------------------------------------------------------------------------
lc_i64 lc_syscall3(lc_i64 n, lc_i64 a, lc_i64 b, lc_i64 c) {
    return sys(n, a, b, c);
}

lc_i64 lc_syscall4(lc_i64 n, lc_i64 a, lc_i64 b, lc_i64 c, lc_i64 d) {
    return sys4(n, a, b, c, d);
}

// ---------------------------------------------------------------------------
// Fault handler (§14.2, T-STACK). Both a runaway recursion and a bad raw
// pointer arrive as SIGSEGV, but only the first is `T-STACK`. The handler
// inspects the kernel's siginfo_t:
//   * `si_addr` (offset 16) is the faulting address.
//   * The interrupted `rsp` is in the ucontext's mcontext (offset 160).
// A wild access is a violated `unchecked` contract, so it returns with
// SIG_DFL restored and the process dies with an honest SIGSEGV.
// ---------------------------------------------------------------------------
struct ksigaction {
    void (*handler)(int, void *, void *);
    unsigned long flags;
    void (*restorer)(void);
    unsigned long mask;
};
struct kstack {
    void *ss_sp;
    int   ss_flags;
    unsigned long ss_size;
};

#define SI_ADDR_OFFSET 16
#define UCTX_RSP_OFFSET 160
#define GUARD_WINDOW (16 * 4096)

static char alt_stack[ALT_STACK_SIZE];

// The restorer the kernel expects for SA_RESTORER on x86-64: invoke
// `rt_sigreturn` (syscall 15).
static void sigrestorer(void) {
    __asm__ volatile("mov $15, %rax\n\tsyscall");
}

static void segv_handler(int sig, void *info, void *uctx) {
    unsigned long fault;
    unsigned long rsp;
    (void) sig;
    fault = *(unsigned long *) ((char *) info + SI_ADDR_OFFSET);
    rsp = *(unsigned long *) ((char *) uctx + UCTX_RSP_OFFSET);
    if (fault >= 4096 && fault <= rsp && (rsp - fault) < GUARD_WINDOW) {
        out_fd = 2;
        out_str("TRAP  T-STACK  stack exhausted\n");
        out_flush();
        lc_os_exit(70);
        for (;;) { }
    }
    // Not the guard page: a bad access that violates an `unchecked` contract.
    // SA_RESETHAND restored SIG_DFL, so returning lets it fault honestly.
    out_flush();
    return;
}

static int install_stack_guard(void) {
    struct kstack ss;
    struct ksigaction sa;
    lc_i64 r;

    ss.ss_sp = alt_stack;
    ss.ss_flags = 0;
    ss.ss_size = ALT_STACK_SIZE;
    r = sys(SYS_sigaltstack, PTR(&ss), 0, 0);
    if (r < 0) { return -1; }

    sa.handler = segv_handler;
    sa.flags = SA_ONSTACK | SA_SIGINFO | SA_RESTORER | SA_RESETHAND;
    sa.restorer = sigrestorer;
    sa.mask = 0;
    r = sys4(SYS_rt_sigaction, SIGSEGV, PTR(&sa), 0, 8);
    if (r < 0) { return -1; }
    return 0;
}

void lc_platform_install_stack_guard(void) {
    (void) install_stack_guard();
}

// ---------------------------------------------------------------------------
// Entry point. The program's `main` is emitted by the compiler as
// `harmony_main`. `_start` captures the initial stack before realigning for
// the SysV C ABI and calls this normal C function.
// ---------------------------------------------------------------------------
__attribute__((noreturn)) void lc_start(long *sp);
__attribute__((noreturn)) void lc_start(long *sp) {
    int code;
    int argc = (int) sp[0];
    lc_set_args(argc, (char **) &sp[1], (char **) &sp[1 + argc + 1]);
    lc_platform_install_stack_guard();
    code = harmony_main();
    out_flush();
    lc_os_exit(code & 0xff);
    for (;;) { }
}

__attribute__((naked, noreturn)) void _start(void) {
    __asm__ volatile(
        "xor %rbp, %rbp\n"
        "mov %rsp, %rdi\n"
        "and $-16, %rsp\n"
        "call lc_start\n"
        "hlt\n");
}
