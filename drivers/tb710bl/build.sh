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
  -c "$DIR/tb710bl.c" \
  -o "$OUT/tb710bl.obj"

lld-link \
  /DRIVER:WDM \
  /SUBSYSTEM:NATIVE,10.0 \
  /ENTRY:DriverEntry \
  /NODEFAULTLIB \
  /MACHINE:ARM64 \
  /DYNAMICBASE \
  /TSAWARE:NO \
  /RELEASE \
  /OPT:REF \
  /OPT:ICF \
  /OUT:"$OUT/tb710bl.sys" \
  "$OUT/tb710bl.obj" \
  "$LIBDIR/ntoskrnl.lib"

cp "$DIR/install_bl.ps1" "$OUT/install_bl.ps1"
ls -la "$OUT/tb710bl.sys"
llvm-objdump -p "$OUT/tb710bl.sys" | sed -n '/The Import Tables/,$p'
