// Core LLVM-C bridge, shared by the compiler's full shim and by the small
// object embedded into programs that call the LLVM API (self rebuilds).
// Defines only parse/optimise/emit functions; no linker dependency here.
#ifndef HARMONY_LLVMC_CORE_CPP
#define HARMONY_LLVMC_CORE_CPP

#include <cstdio>
#include <cstring>

#include <llvm-c/Core.h>
#include <llvm-c/Error.h>
#include <llvm-c/IRReader.h>
#include <llvm-c/Target.h>
#include <llvm-c/TargetMachine.h>
#include <llvm-c/Transforms/PassBuilder.h>

static char hc_error[8192];

static void hc_set(const char *msg) {
    if (!msg) msg = "unknown LLVM-C error";
    std::snprintf(hc_error, sizeof(hc_error), "%s", msg);
    std::fprintf(stderr, "harmony: llvm-c: %s\n", hc_error);
}

extern "C" const char *hc_llvm_error(void) { return hc_error; }

extern "C" void hc_llvm_init(void) {
    static bool done = false;
    if (done) return;
    LLVMInitializeNativeTarget();
    LLVMInitializeNativeAsmPrinter();
    LLVMInitializeNativeAsmParser();
    done = true;
}

extern "C" void *hc_llvm_parse_c(const char *text, unsigned long len) {
    hc_error[0] = 0;
    hc_llvm_init();
    LLVMMemoryBufferRef buf =
        LLVMCreateMemoryBufferWithMemoryRangeCopy(text, len, "harmony-ir");
    if (!buf) { hc_set("could not copy the IR buffer"); return nullptr; }
    LLVMModuleRef mod = nullptr;
    char *err = nullptr;
    // LLVMParseIRInContext takes ownership of the buffer on both paths.
    if (LLVMParseIRInContext(LLVMGetGlobalContext(), buf, &mod, &err) != 0) {
        hc_set(err ? err : "IR parse failed");
        if (err) LLVMDisposeMessage(err);
        return nullptr;
    }
    return mod;
}

static const char *hc_passes(const char *opt) {
    if (!opt) return "default<O2>";
    if (std::strcmp(opt, "-O0") == 0) return "default<O0>";
    if (std::strcmp(opt, "-O1") == 0 || std::strcmp(opt, "-Og") == 0) return "default<O1>";
    if (std::strcmp(opt, "-Os") == 0) return "default<Os>";
    if (std::strcmp(opt, "-Oz") == 0) return "default<Oz>";
    return "default<O2>";
}

static LLVMCodeGenOptLevel hc_level(const char *opt) {
    if (opt && std::strcmp(opt, "-O0") == 0) return LLVMCodeGenLevelNone;
    if (opt && (std::strcmp(opt, "-O1") == 0 || std::strcmp(opt, "-Og") == 0 ||
                std::strcmp(opt, "-Os") == 0 || std::strcmp(opt, "-Oz") == 0)) {
        return LLVMCodeGenLevelLess;
    }
    return LLVMCodeGenLevelAggressive;
}

static bool hc_same_arch(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b && *a == *b && *a != '-') { ++a; ++b; }
    return (*a == '-' || *a == 0) && (*b == '-' || *b == 0);
}

extern "C" int hc_llvm_object_c(void *module, const char *obj, const char *opt) {
    hc_error[0] = 0;
    if (!module || !obj) { hc_set("null module or object path"); return 1; }
    hc_llvm_init();
    char *default_triple = LLVMGetDefaultTargetTriple();
    const char *module_triple = LLVMGetTarget((LLVMModuleRef) module);
    char *triple = LLVMNormalizeTargetTriple(
        (module_triple && module_triple[0]) ? module_triple : default_triple);
    LLVMTargetRef target = nullptr;
    char *err = nullptr;
    if (!triple) {
        hc_set("could not normalize target triple");
        LLVMDisposeMessage(default_triple);
        return 1;
    }
    if (LLVMGetTargetFromTriple(triple, &target, &err) != 0) {
        hc_set(err ? err : "no target for module triple");
        if (err) LLVMDisposeMessage(err);
        LLVMDisposeMessage(triple);
        LLVMDisposeMessage(default_triple);
        return 1;
    }
    // Use the host CPU only when the module targets the host architecture;
    // cross-target IR gets the target's generic CPU instead of a hardcoded
    // "x86-64" string that would be wrong on ARM/RISC-V.
    char *cpu = nullptr;
    char *features = nullptr;
    if (hc_same_arch(triple, default_triple)) {
        cpu = LLVMGetHostCPUName();
        features = LLVMGetHostCPUFeatures();
    }
    // Windows COFF objects use their own default relocation model; ELF/Mach-O
    // hosted objects stay PIC so PIE links work.
    LLVMRelocMode reloc = LLVMRelocPIC;
    if (std::strstr(triple, "windows") != nullptr) reloc = LLVMRelocDefault;
    LLVMTargetMachineRef tm = LLVMCreateTargetMachine(
        target, triple, cpu ? cpu : "", features ? features : "",
        hc_level(opt), reloc, LLVMCodeModelDefault);
    if (cpu) LLVMDisposeMessage(cpu);
    if (features) LLVMDisposeMessage(features);
    LLVMDisposeMessage(triple);
    LLVMDisposeMessage(default_triple);
    if (!tm) { hc_set("could not create a target machine"); return 1; }
    LLVMTargetDataRef dl = LLVMCreateTargetDataLayout(tm);
    LLVMSetModuleDataLayout((LLVMModuleRef)module, dl);
    LLVMPassBuilderOptionsRef pb = LLVMCreatePassBuilderOptions();
    LLVMErrorRef perr = LLVMRunPasses((LLVMModuleRef)module, hc_passes(opt), tm, pb);
    LLVMDisposePassBuilderOptions(pb);
    if (perr) {
        hc_set(LLVMGetErrorMessage(perr));
        LLVMConsumeError(perr);
        LLVMDisposeTargetData(dl);
        LLVMDisposeTargetMachine(tm);
        return 1;
    }
    int rc = 0;
    if (LLVMTargetMachineEmitToFile(tm, (LLVMModuleRef)module, obj,
                                    LLVMObjectFile, &err) != 0) {
        hc_set(err ? err : "object emission failed");
        if (err) LLVMDisposeMessage(err);
        rc = 1;
    }
    LLVMDisposeTargetData(dl);
    LLVMDisposeTargetMachine(tm);
    return rc;
}

extern "C" void hc_llvm_dispose_c(void *module) {
    if (module) LLVMDisposeModule((LLVMModuleRef)module);
}

#endif
