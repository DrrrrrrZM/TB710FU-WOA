#!/usr/bin/env bash
# Build tb710audio.sys (ARM64) with clang/lld against the locally extracted WDK headers and the
# import libs generated from the tablet's portcls.sys/ntoskrnl.exe/hal.dll exports.
set -euo pipefail
DIR="$(cd "$(dirname "$0")" && pwd)"
LIBDIR="${LIBDIR:-$DIR/../../woa-drivers/wdk-arm64/lib}"
WDK="${WDK:-$DIR/../../woa-drivers/wdk-26100/c/Include/10.0.26100.0}"
OUT="$DIR/out"
mkdir -p "$OUT"

TARGET_COMMON=(
  --target=aarch64-pc-windows-msvc
  -ffreestanding -fno-stack-protector -mno-outline-atomics -mgeneral-regs-only
  -D_ARM64_=1 -DARM64=1 -D_WIN64_=1 -DWINNT=1 -D_WIN32_WINNT=0x0A00 -DNTDDI_VERSION=0x0A000010
  -O2
  # WDK headers are authored for a case-insensitive FS and use MSVC-only macro tricks; they are
  # included as system headers below so their warnings never reach -Werror.
  -Wno-nonportable-include-path -Wno-ignored-attributes -Wno-invalid-token-paste
)
INCLUDES=(-isystem "$OUT/casefix" -isystem "$WDK/km" -isystem "$WDK/km/crt" -isystem "$WDK/shared" -I"$DIR")

# Windows include names differ only by case from the extracted ones; add the aliases the WDK
# headers ask for (found by iterating the compiler rather than hardcoding a list).
mkdir -p "$OUT/casefix"
for _ in $(seq 1 40); do
  miss=$(clang "${TARGET_COMMON[@]}" "${INCLUDES[@]}" -c "$DIR/tb710aud_hw.c" -o /dev/null 2>&1 \
         | grep -o "fatal error: '[^']*' file not found" | head -1 \
         | sed "s/.*'\(.*\)'.*/\1/" || true)
  [ -z "$miss" ] && break
  src=$(find "$WDK/km" "$WDK/km/crt" "$WDK/shared" -iname "$(basename "$miss")" | head -1)
  [ -z "$src" ] && { echo "cannot resolve WDK header $miss"; exit 1; }
  ln -sf "$src" "$OUT/casefix/$miss"
done

echo "=== 1/4 compiling tb710mic_hw.c (ARM64 C, -Werror) ==="
clang "${TARGET_COMMON[@]}" -std=c11 -Wall -Wextra -Werror "${INCLUDES[@]}" \
  -c "$DIR/tb710mic_hw.c" -o "$OUT/tb710mic_hw.obj"

echo "=== 2/4 compiling tb710aud_hw.c (ARM64 C, -Werror) ==="
clang "${TARGET_COMMON[@]}" -std=c11 -Wall -Wextra -Werror "${INCLUDES[@]}" \
  -c "$DIR/tb710aud_hw.c" -o "$OUT/tb710aud_hw.obj"

echo "=== 3/4 compiling tb710audio.cpp (ARM64 C++ PortCls) ==="
# The donor PortCls file is not warning-clean under clang (its CUnknownBase singleton pattern
# warns about non-virtual destructors); -Wall -Wextra without -Werror for this file only.
clang++ "${TARGET_COMMON[@]}" -std=c++17 -fms-extensions -fno-exceptions -fno-rtti \
  -Wall -Wextra -Wno-delete-non-abstract-non-virtual-dtor -Wno-unknown-warning-option \
  -Wno-unused-parameter -Wno-missing-field-initializers -Wno-missing-braces "${INCLUDES[@]}" \
  -c "$DIR/tb710audio.cpp" -o "$OUT/tb710audio.obj"

echo "=== 4/4 linking tb710audio.sys ==="
lld-link \
  /DRIVER:WDM \
  /SUBSYSTEM:NATIVE,10.0 \
  /ENTRY:DriverEntry \
  /NODEFAULTLIB \
  /MACHINE:ARM64 \
  /FIXED:NO /DYNAMICBASE \
  /TSAWARE:NO \
  /RELEASE \
  /OPT:REF /OPT:ICF \
  /MERGE:_TEXT=.text \
  /OUT:"$OUT/tb710audio.sys" \
  "$OUT/tb710audio.obj" \
  "$OUT/tb710aud_hw.obj" \
  "$OUT/tb710mic_hw.obj" \
  "$LIBDIR/ntoskrnl.lib" \
  "$LIBDIR/hal.lib" \
  "$LIBDIR/portcls.lib"

cp "$DIR/tb710audio.inf" "$OUT/tb710audio.inf"
ls -la "$OUT/tb710audio.sys" "$OUT/tb710audio.inf"
llvm-objdump -p "$OUT/tb710audio.sys" | grep -E "Machine|Subsystem|AddressOfEntryPoint|DLL Name" -A 1
