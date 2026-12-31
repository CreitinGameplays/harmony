// Host entry point for compilers/programs linked against libLLVM.
//
// The freestanding runtime's `_start` is renamed at build time so the normal
// C runtime startup can run first (libLLVM needs libc and TLS initialised).
// This wrapper calls the Harmony `main`, which the compiler mangles to
// `harmony_main`, then flushes the runtime's output buffer.
//
// The environment pointer is spelled differently per C runtime (`environ` on
// POSIX, `_environ` with MSVC's CRT on Windows); isolate that here rather than
// assuming a POSIX host in the portable runtime.
extern int harmony_main(void);
extern void lc_flush(void);
extern void lc_host_init(int argc, char **argv, char **envp);

#if defined(_WIN32)
#include <stdlib.h>
static char **lc_environ_ptr(void) { return _environ; }
#else
extern char **environ;
static char **lc_environ_ptr(void) { return environ; }
#endif

int main(int argc, char **argv) {
    lc_host_init(argc, argv, lc_environ_ptr());
    int code = harmony_main();
    lc_flush();
    return code & 0xff;
}
