// Full LLVM shim linked into the compiler binary: the core LLVM-C bridge plus
// an embedded LLD linker. Generated programs never spawn clang or ld.
//
// Platform backends are selected at compile time for the HOST toolchain:
// Linux links ELF via LLD's ELF driver; macOS/Windows will use their own LLD
// driver and runtime discovery. All Linux-only paths (crt objects, dynamic
// linker, GNU libdirs, dladdr) live inside the `#if defined(__linux__)`
// section below.
#include "llvmc_core.cpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <llvm/Config/llvm-config.h>
#include <llvm/ADT/ArrayRef.h>
#include <llvm/Support/raw_ostream.h>
#include <lld/Common/Driver.h>

#if defined(__linux__) || defined(__APPLE__)
#include <dlfcn.h>
#include <libgen.h>
#include <limits.h>
#include <unistd.h>
#endif
#if defined(__linux__)
LLD_HAS_DRIVER(elf)
#elif defined(__APPLE__)
LLD_HAS_DRIVER(macho)
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
LLD_HAS_DRIVER(coff)
#endif

static bool hc_exists(const std::string &p) {
    return std::filesystem::exists(p) && !std::filesystem::is_directory(p);
}

static std::string hc_first(const std::vector<std::string> &candidates) {
    for (const auto &p : candidates) if (hc_exists(p)) return p;
    return "";
}

static int hc_lld_fail(char *errbuf, int errlen, const char *msg) {
    hc_set(msg);
    if (errbuf && errlen > 0) {
        std::size_t n = std::min((std::size_t) errlen - 1, std::strlen(msg));
        if (n > 0) std::memcpy(errbuf, msg, n);
        errbuf[n] = 0;
    }
    return 1;
}

#if defined(__linux__)
// GNU multiarch directory name for the host architecture (Linux libc layout).
static std::string hc_arch_dir() {
    char *triple = LLVMGetDefaultTargetTriple();
    std::string t(triple ? triple : "");
    LLVMDisposeMessage(triple);
    if (t.rfind("x86_64", 0) == 0) return "x86_64-linux-gnu";
    if (t.rfind("aarch64", 0) == 0) return "aarch64-linux-gnu";
    if (t.rfind("riscv64", 0) == 0) return "riscv64-linux-gnu";
    return "";
}

// Finds a GCC runtime startup object (crtbeginS.o/crtendS.o) under the host's
// compiler runtime directories. Linux-only because the layout is distro/GCC
// specific; other OSes use their own CRT discovery backend.
static std::string hc_gcc_crt_dir(const std::string &filename) {
    std::string arch = hc_arch_dir();
    std::vector<std::filesystem::path> roots = {
        "/usr/lib/gcc", "/usr/lib/gcc-cross", "/usr/local/lib/gcc"};
    std::vector<std::string> found;
    for (const auto &root : roots) {
        std::error_code ec;
        if (!std::filesystem::exists(root, ec)) continue;
        for (const auto &archdir : std::filesystem::directory_iterator(root, ec)) {
            if (!archdir.is_directory()) continue;
            for (const auto &verdir : std::filesystem::directory_iterator(archdir.path(), ec)) {
                if (!verdir.is_directory()) continue;
                std::string candidate = (verdir.path() / filename).string();
                if (!hc_exists(candidate)) continue;
                if (arch.empty() ||
                    archdir.path().filename().string().find(arch) != std::string::npos) {
                    found.push_back(candidate);
                }
            }
        }
    }
    if (found.empty()) return "";
    std::sort(found.begin(), found.end());
    return found.back();
}

static std::string hc_dynamic_linker(const std::string &arch) {
    if (arch == "aarch64-linux-gnu") {
        return hc_first({"/lib/ld-linux-aarch64.so.1",
                         "/lib/aarch64-linux-gnu/ld-linux-aarch64.so.1"});
    }
    if (arch == "riscv64-linux-gnu") {
        return hc_first({"/lib/ld-linux-riscv64-lp64d.so.1",
                         "/lib/riscv64-linux-gnu/ld-linux-riscv64-lp64d.so.1"});
    }
    return hc_first({"/lib64/ld-linux-x86-64.so.2",
                     "/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2",
                     "/usr/lib/x86_64-linux-gnu/ld-linux-x86-64.so.2"});
}
#endif

static std::string hc_llvm_lib_dir() {
#if defined(__linux__) || defined(__APPLE__)
    Dl_info info;
    if (dladdr((void *)&LLVMGetGlobalContext, &info) != 0 && info.dli_fname) {
        char buf[PATH_MAX];
        char *copy = strdup(info.dli_fname);
        std::string dir = dirname(copy);
        free(copy);
        if (realpath(dir.c_str(), buf)) return buf;
        return dir;
    }
#elif defined(_WIN32)
    HMODULE mod = GetModuleHandleA("LLVM.dll");
    if (!mod) mod = GetModuleHandleA(nullptr);
    if (mod) {
        char buf[MAX_PATH];
        DWORD n = GetModuleFileNameA(mod, buf, MAX_PATH);
        if (n > 0) {
            std::filesystem::path p(std::string(buf, n));
            return p.parent_path().string();
        }
    }
#endif
    return "";
}

#if defined(__linux__)
// Links ELF objects with LLD in-process. `flags`: bit 0 includes the embedded
// host runtime objects; bit 1 also includes the small LLVM-C core object
// (needed when the program itself calls the LLVM API, i.e. a self rebuild).
static int hc_lld_link_elf(int nobj, const char **objs, const char *output,
                           int flags, char *errbuf, int errlen) {
    std::vector<std::string> args;
    args.push_back("ld.lld");
    args.push_back("-flavor"); args.push_back("gnu");
    args.push_back("--hash-style=gnu");
    args.push_back("--eh-frame-hdr");
    args.push_back("-m");
    std::string arch = hc_arch_dir();
    if (arch == "aarch64-linux-gnu") args.push_back("aarch64linux");
    else if (arch == "riscv64-linux-gnu") args.push_back("elf64lriscv");
    else args.push_back("elf_x86_64");
    args.push_back("-pie");
    std::string ldso = hc_dynamic_linker(arch);
    if (ldso.empty()) { return hc_lld_fail(errbuf, errlen, "could not find the dynamic linker"); }
    args.push_back("-dynamic-linker"); args.push_back(ldso);
    args.push_back("-o"); args.push_back(output);

    std::string crt1 = hc_first({"/usr/lib/" + arch + "/Scrt1.o", "/lib/" + arch + "/Scrt1.o"});
    std::string crti = hc_first({"/usr/lib/" + arch + "/crti.o", "/lib/" + arch + "/crti.o"});
    std::string crtn = hc_first({"/usr/lib/" + arch + "/crtn.o", "/lib/" + arch + "/crtn.o"});
    std::string crtbegin = hc_gcc_crt_dir("crtbeginS.o");
    std::string crtend = hc_gcc_crt_dir("crtendS.o");
    if (crt1.empty() || crti.empty() || crtn.empty() || crtbegin.empty() || crtend.empty()) {
        return hc_lld_fail(errbuf, errlen, "could not find the C runtime startup objects");
    }
    args.push_back(crt1);
    args.push_back(crti);
    args.push_back(crtbegin);
    args.push_back("-L" + std::filesystem::path(crtbegin).parent_path().string());
    args.push_back("-L/usr/lib/" + arch);
    args.push_back("-L/lib/" + arch);
    args.push_back("-L/usr/lib64");
    args.push_back("-L/lib64");
    std::string libdir = hc_llvm_lib_dir();
    if (libdir.empty()) { return hc_lld_fail(errbuf, errlen, "could not locate libLLVM"); }
    args.push_back("-L" + libdir);
    args.push_back("-rpath"); args.push_back(libdir);

    // The caller supplies the runtime and LLVM-C shim objects alongside the
    // freshly generated objects. They are inputs to LLD, not external tools.
    (void)flags;
    for (int i = 0; i < nobj; ++i) args.push_back(objs[i] ? objs[i] : "");

    // The embedded shim itself contains LLD, so a self-rebuilt compiler also
    // needs the LLD archives and their system dependencies at link time.
    args.push_back("-llldELF");
    args.push_back("-llldCommon");
    args.push_back("-lLLVM-" + std::to_string(LLVM_VERSION_MAJOR));
    args.push_back("-lstdc++"); args.push_back("-lpthread");
    args.push_back("-lrt"); args.push_back("-ldl"); args.push_back("-lm");
    args.push_back("-lz"); args.push_back("-lzstd"); args.push_back("-lxml2");
    args.push_back("-lgcc");
    args.push_back("--as-needed"); args.push_back("-lgcc_s"); args.push_back("--no-as-needed");
    args.push_back("-lc");
    args.push_back("-lgcc");
    args.push_back("--as-needed"); args.push_back("-lgcc_s"); args.push_back("--no-as-needed");
    args.push_back(crtend);
    args.push_back(crtn);

    std::vector<const char *> cargs;
    for (auto &s : args) cargs.push_back(s.c_str());
    std::string out, errout;
    llvm::raw_string_ostream os(out), es(errout);
    auto r = lld::lldMain(llvm::ArrayRef<const char *>(cargs.data(), cargs.size()),
                          os, es, {{lld::Gnu, &lld::elf::link}});
    os.flush();
    es.flush();
    if (!out.empty()) std::fwrite(out.data(), 1, out.size(), stdout);
    if (r.retCode != 0) {
        std::string msg = errout.empty() ? "lld failed" : errout;
        hc_set(msg.c_str());
        if (errbuf && errlen > 0) {
            std::size_t n = std::min((std::size_t) errlen - 1, msg.size());
            if (n > 0) std::memcpy(errbuf, msg.data(), n);
            errbuf[n] = 0;
        }
    }
    return r.retCode;
}
#endif

// Public linker entry point. The host OS selects the embedded LLD driver;
// platforms without a compiled-in backend report a clear error so callers can
// fall back to `--backend=clang` (which invokes the platform toolchain).
// TODO: implement embedded Mach-O/COFF LLD link backends with host SDK/lib
// discovery for macOS and Windows.
extern "C" int hc_lld_link(int nobj, const char **objs, const char *output,
                           int flags, char *errbuf, int errlen) {
    hc_error[0] = 0;
#if defined(__linux__)
    return hc_lld_link_elf(nobj, objs, output, flags, errbuf, errlen);
#elif defined(__APPLE__)
    (void) nobj; (void) objs; (void) output; (void) flags;
    return hc_lld_fail(errbuf, errlen,
                       "embedded LLD Mach-O link backend is not implemented yet");
#elif defined(_WIN32)
    (void) nobj; (void) objs; (void) output; (void) flags;
    return hc_lld_fail(errbuf, errlen,
                       "embedded LLD COFF link backend is not implemented yet");
#else
    (void) nobj; (void) objs; (void) output; (void) flags;
    return hc_lld_fail(errbuf, errlen, "no embedded linker backend for this host");
#endif
}
