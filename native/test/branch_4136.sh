#!/bin/bash
set -euo pipefail
: "$W" "$CODE" "$BUILD" "$DEVKITPRO"
OUT="$W/local/native"
QEMU="$HOME/.local/share/nexo/validation/qemu-aarch64-static"
mkdir -p "$BUILD/slotcheck"
cd "$BUILD/slotcheck"
aarch64-none-elf-ar p "$CODE/libgamecode.a" code_059.o >old.o
cp "$OUT/code_059.o" fixed.o
for build in old fixed;do
    # Unrelated external calls are forbidden. Give each a stub that fails the
    # test if reached. Unreferenced functions are removed by --gc-sections.
    aarch64-none-elf-nm -u "$build.o" | awk '$1=="U" && $2 !~ /^(ppc_dispatch|ppc_mem_base_var|f_0269EF98|f_0269F018|f_0269F020)$/ {print ".global " $2 "\n" $2 ":\nb unexpected"}' > guards.S
    aarch64-none-elf-gcc -O1 -fno-stack-protector -static -nostdlib -ffunction-sections -fdata-sections \
      -D__SWITCH__ -I"$OUT/regen-011" -Wl,--gc-sections,-e,_start "$W/native/test/branch_4136.c" guards.S "$build.o" -o "$build"
    i=0
    for char in {A..P}; do
        rc=0
        "$QEMU" "./$build" "$char" || rc=$?
        expected=0
        if [ "$build" = old ] && (( i>0 ));then expected=$((64+i));fi
        printf '%s case %d target %08x exit %d (expected %d)\n' "$build" "$i" "$((0x02836384+4*i))" "$rc" "$expected"
        [ "$rc" = "$expected" ] || exit 1
        i=$((i+1))
    done
done
