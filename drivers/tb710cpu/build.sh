#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
LIBDIR="$DIR/../wdk-arm64/lib"
OUT="$DIR/out"
mkdir -p "$OUT"

clang \
  --target=aarch64-pc-windows-msvc \
  -std=c11 \
  -O2 \
  -Wall -Wextra -Werror \
  -ffreestanding \
  -fno-stack-protector \
  -fno-exceptions \
  -mno-outline-atomics \
  -mgeneral-regs-only \
  -c "$DIR/tb710cpu.c" \
  -o "$OUT/tb710cpu.obj"

lld-link \
  /DRIVER \
  /SUBSYSTEM:NATIVE,10.0 \
  /ENTRY:DriverEntry \
  /NODEFAULTLIB \
  /MACHINE:ARM64 \
  /DYNAMICBASE \
  /TSAWARE:NO \
  /RELEASE \
  /OPT:REF \
  /OPT:ICF \
  /OUT:"$OUT/tb710cpu.sys" \
  "$OUT/tb710cpu.obj" \
  "$LIBDIR/ntoskrnl.lib"

cp "$DIR/install_cpu.ps1" "$OUT/install_cpu.ps1"
ls -la "$OUT/tb710cpu.sys"
llvm-objdump -p "$OUT/tb710cpu.sys" | sed -n '/The Import Tables/,$p'
