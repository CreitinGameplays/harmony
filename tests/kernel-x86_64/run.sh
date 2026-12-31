#!/usr/bin/env bash
# Build and boot the minimal x86-64 kernel under QEMU.
set -eu

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
. "$ROOT/tests/env.sh"
DIR="$ROOT/tests/kernel-x86_64"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

clang -c -ffreestanding -fno-pic -fno-stack-protector -mno-red-zone \
      -O2 "$DIR/native.c" -o "$TMP/native.o"
clang -c -ffreestanding -fno-pic -mno-red-zone \
      "$DIR/boot.S" -o "$TMP/boot.o"
ld -r "$TMP/native.o" "$TMP/boot.o" -o "$TMP/support.o"

"$HARMONY" build --freestanding --target=x86_64-none --entry=_start \
    --linker-script="$DIR/kernel.ld" --link-obj="$TMP/support.o" \
    "$DIR/kernel.harmony" -o "$TMP/kernel.elf"

# QEMU's multiboot loader only accepts ELF32; wrap the 64-bit image's sections
# as ELF32 (the machine code inside is still x86-64 and boot.S enters long mode).
objcopy -O elf32-i386 "$TMP/kernel.elf" "$TMP/kernel32.elf"

if ! command -v qemu-system-x86_64 >/dev/null 2>&1; then
    echo "skip qemu boot (qemu-system-x86_64 not installed)"
    exit 0
fi

set +e
timeout 5s qemu-system-x86_64 -kernel "$TMP/kernel32.elf" -display none \
    -serial "file:$TMP/serial.log" -monitor none -no-reboot >/dev/null 2>"$TMP/qemu.err"
serial="$(cat "$TMP/serial.log" 2>/dev/null || true)"
set -e

if printf '%s' "$serial" | grep -q '^serial ok$' \
   && printf '%s' "$serial" | grep -q '^vga ok$'; then
    printf 'ok   x86-64 kernel: %s\n' "$(printf '%s' "$serial" | tr '\n' ' ')"
else
    printf 'FAIL x86-64 kernel serial output: %s\n' "$(printf '%s' "$serial" | tr '\n' ' ')"
    sed 's/^/     /' "$TMP/qemu.err" | head -20
    exit 1
fi

# Trap path: on_trap receives TrapCode::Index and prints T-INDEX.
"$HARMONY" build --freestanding --target=x86_64-none --entry=_start \
    --linker-script="$DIR/kernel.ld" --link-obj="$TMP/support.o" \
    "$DIR/trap.harmony" -o "$TMP/trap.elf"
objcopy -O elf32-i386 "$TMP/trap.elf" "$TMP/trap32.elf"
set +e
timeout 5s qemu-system-x86_64 -kernel "$TMP/trap32.elf" -display none \
    -serial "file:$TMP/trap.log" -monitor none -no-reboot >/dev/null 2>"$TMP/trap.err"
trap_serial="$(cat "$TMP/trap.log" 2>/dev/null || true)"
set -e
if printf '%s' "$trap_serial" | grep -q '^T-INDEX$'; then
    printf 'ok   x86-64 kernel trap path: %s\n' "$(printf '%s' "$trap_serial" | tr '\n' ' ')"
else
    printf 'FAIL x86-64 kernel trap output: %s\n' "$(printf '%s' "$trap_serial" | tr '\n' ' ')"
    sed 's/^/     /' "$TMP/trap.err" | head -20
    exit 1
fi

# --with-alloc allocation path: Vec, alloc module, Heap, Shared, and NdVec all
# allocate over a bare-metal bump allocator and print their check lines.
"$HARMONY" build --freestanding --with-alloc --target=x86_64-none --entry=_start \
    --linker-script="$DIR/kernel.ld" --link-obj="$TMP/support.o" \
    "$DIR/alloc.harmony" -o "$TMP/alloc.elf"
objcopy -O elf32-i386 "$TMP/alloc.elf" "$TMP/alloc32.elf"
set +e
timeout 5s qemu-system-x86_64 -kernel "$TMP/alloc32.elf" -display none \
    -serial "file:$TMP/alloc.log" -monitor none -no-reboot >/dev/null 2>"$TMP/alloc.err"
alloc_serial="$(cat "$TMP/alloc.log" 2>/dev/null || true)"
set -e
if printf '%s' "$alloc_serial" | grep -q '^alloc ok$' \
   && printf '%s' "$alloc_serial" | grep -q '^vec ok$' \
   && printf '%s' "$alloc_serial" | grep -q '^heap ok$' \
   && printf '%s' "$alloc_serial" | grep -q '^shared ok$' \
   && printf '%s' "$alloc_serial" | grep -q '^nd ok$'; then
    printf 'ok   x86-64 kernel with-alloc path: %s\n' "$(printf '%s' "$alloc_serial" | tr '\n' ' ')"
else
    printf 'FAIL x86-64 kernel with-alloc output: %s\n' "$(printf '%s' "$alloc_serial" | tr '\n' ' ')"
    sed 's/^/     /' "$TMP/alloc.err" | head -20
    exit 1
fi
