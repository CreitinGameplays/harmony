// library/runtime/rt_freestanding.c — the only runtime object a bare-metal
// Harmony binary links.
//
// The compiler keeps bounds, overflow, divide-by-zero, and shift checks in
// the generated code, but a freestanding binary supplies its own `on_trap`
// (TRAP-01 when missing) and entry point (`_start` by default). LLVM can still
// synthetize calls to the four standard memory builtins for large aggregate
// copies and zeroed arrays, so this object provides exactly those symbols and
// nothing else: no libc, no OS calls, no allocator, no output.
//
// `__SIZE_TYPE__` is the compiler's own size type, so this stays correct on
// LLP64 Windows (where `unsigned long` is only 32 bits) as well as LP64 hosts.

typedef __SIZE_TYPE__ usize_t;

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
