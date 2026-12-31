// Minimal multiboot1 entry: set up identity-mapped 2 MiB pages for the first
// 1 GiB, enter 64-bit long mode, and call the Harmony `kernel_main`.
// The multiboot header must be in the first 8 KiB of the image; the linker
// script places .multiboot first.

.set MB_MAGIC,    0x1BADB002
.set MB_FLAGS,    0
.set MB_CHECKSUM, -(MB_MAGIC + MB_FLAGS)

.section .multiboot, "a"
.align 4
.long MB_MAGIC
.long MB_FLAGS
.long MB_CHECKSUM

.section .text
.code32
.global _start
_start:
    cli
    mov $stack_top, %esp
    mov %esp, %ebp

    // Load our GDT (0x08: 64-bit code, 0x10: flat data).
    lgdt gdt64_ptr

    // Enable SSE: clang may emit xmm instructions (xorps/movaps) for
    // aggregate zeroing/copies even in freestanding code. CR0.EM=0, MP=1,
    // CR4.OSFXSR=1, OSXMMEXCPT=1.
    mov %cr0, %eax
    and $0xFFFFFFFB, %eax
    or $0x2, %eax
    mov %eax, %cr0

    // CR4.PAE = 1
    mov %cr4, %eax
    or $0x20, %eax
    // CR4.OSFXSR | CR4.OSXMMEXCPT
    or $0x600, %eax
    mov %eax, %cr4

    // EFER.LME = 1 (MSR 0xC0000080, bit 8)
    mov $0xC0000080, %ecx
    rdmsr
    or $0x100, %eax
    wrmsr

    // Identity page table root.
    mov $pml4, %eax
    mov %eax, %cr3

    // CR0.PG | CR0.PE
    mov %cr0, %eax
    or $0x80000001, %eax
    mov %eax, %cr0

    // Far jump to the 64-bit code segment.
    ljmp $0x08, $long_mode_start

.code64
long_mode_start:
    mov $0x10, %ax
    mov %ax, %ds
    mov %ax, %es
    mov %ax, %fs
    mov %ax, %gs
    mov %ax, %ss
    mov $stack_top, %rsp
    and $-16, %rsp
    call kernel_main
1:
    hlt
    jmp 1b

.section .data
.align 8
gdt64:
    .quad 0
    .quad 0x00AF9A000000FFFF    // 0x08: 64-bit code
    .quad 0x00AF92000000FFFF    // 0x10: flat data
gdt64_end:
gdt64_ptr:
    .word gdt64_end - gdt64 - 1
    .quad gdt64

.align 4096
pml4:
    .quad pdpt + 0x3
    .rept 511
    .quad 0
    .endr

.align 4096
pdpt:
    .quad pd + 0x3
    .rept 511
    .quad 0
    .endr

.align 4096
pd:
    .set i, 0
    .rept 512
    .quad (i * 0x200000) + 0x83
    .set i, i + 1
    .endr

.section .bss
.align 16
stack_bottom:
    .skip 16384
stack_top:
