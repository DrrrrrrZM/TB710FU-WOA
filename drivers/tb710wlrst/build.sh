#!/usr/bin/env bash
# Local reference build (CI uses .github/workflows/build-wlrst.yml).
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
LLVM="${LLVM_DIR:-C:/llvm-mingw/llvm-mingw-20261117-ucrt-x86_64}"
WDK="${WDK_DIR:-C:/wdk/c}"
VER="${WDK_VER:-10.0.26100.0}"
OUT="$DIR/out"
mkdir -p "$OUT"

"$LLVM/bin/clang.exe" \
  --target=aarch64-pc-windows-msvc \
  -std=c11 -O2 -Wall -Wextra -Werror \
  -ffreestanding -fno-stack-protector -fno-exceptions \
  -mno-outline-atomics -mgeneral-regs-only \
  -c "$DIR/tb710wlrst.c" -o "$OUT/tb710wlrst.obj"

"$LLVM/bin/ld.lld.exe" -flavor link \
  /DRIVER:WDM /SUBSYSTEM:NATIVE,10.0 /ENTRY:DriverEntry /NODEFAULTLIB \
  /MACHINE:ARM64 /DYNAMICBASE /TSAWARE:NO /RELEASE /OPT:REF /OPT:ICF \
  /OUT:"$OUT/tb710wlrst.sys" "$OUT/tb710wlrst.obj" \
  "$WDK/Lib/$VER/km/arm64/ntoskrnl.lib"

ls -la "$OUT/tb710wlrst.sys"
