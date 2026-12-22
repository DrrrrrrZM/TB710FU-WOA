#!/usr/bin/env bash
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
LIBDIR="$DIR/../wdk-arm64/lib"
OUT="$DIR/out"
mkdir -p "$OUT"

# Host self-check on pure touch sync & TouchBoost logic
cc -std=c11 -O2 -Wall -Wextra -Werror "$DIR/test_touch_sync.c" -o "$OUT/test_touch_sync"
"$OUT/test_touch_sync"

# Host self-check on NT36532 active-pen payload parsing / HID report build
cc -std=c11 -O2 -Wall -Wextra -Werror "$DIR/test_pen_parse.c" -o "$OUT/test_pen_parse"
"$OUT/test_pen_parse"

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
  -c "$DIR/tb710touch.c" \
  -o "$OUT/tb710touch.obj"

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
  /OUT:"$OUT/tb710touch.sys" \
  "$OUT/tb710touch.obj" \
  "$LIBDIR/ntoskrnl.lib" \
  "$LIBDIR/hidclass.lib"

cp "$DIR/tb710touch.inf" "$OUT/tb710touch.inf"
ls -la "$OUT/tb710touch.sys" "$OUT/tb710touch.inf"
llvm-objdump -p "$OUT/tb710touch.sys" | grep -E "Machine|Subsystem|AddressOfEntryPoint|CheckSum|DLL Name|HidRegister|MmMapIo|KeAcquire|IofComplete|PoCallDriver" -A 1
