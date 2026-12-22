#!/usr/bin/env bash
# Build tb710pogo.sys (ARM64 KMDF + VHF, root-enumerated; no ACPI/HID minidriver).
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
REPO_ROOT="$(cd "$DIR/../.." && pwd)"
# Override WDK_ROOT (the WDK "c" directory, containing Include/) and LIBDIR
# (prepared ARM64 import libraries) for a checkout outside this repository.
WDK_ROOT="${WDK_ROOT:-$REPO_ROOT/woa-drivers/wdk-26100/c}"
WDK_INC="$WDK_ROOT/Include"
WDK_VER="$(ls "$WDK_INC" | grep '^10\.' | head -n 1)"
LIBDIR="${LIBDIR:-$REPO_ROOT/drivers/wdk-arm64/lib}"
OUT="$DIR/out"
mkdir -p "$OUT"

CFLAGS=(
  --target=aarch64-pc-windows-msvc
  -std=c11
  -O2
  -ffreestanding
  -fno-stack-protector
  -fno-exceptions
  -fno-rtti
  -mno-outline-atomics
  -mgeneral-regs-only
  -D_KERNEL_MODE=1
  -D_ARM64_=1
  -DUNICODE
  -D_UNICODE
  -D_WIN32_WINNT=0x0A00
  -DNTDDI_VERSION=0x0A000000
  -isystem "$WDK_INC/$WDK_VER/km/crt"
  -isystem "$WDK_INC/$WDK_VER/km"
  -isystem "$WDK_INC/$WDK_VER/shared"
  -isystem "$WDK_INC/$WDK_VER/ucrt"
  -isystem "$WDK_INC/wdf/kmdf/1.15"
  -I"$DIR"
  -Wall -Wextra -Werror -Wno-unused-parameter
)

SRCS=(pogo.c pogo_hw.c pogo_proto.c pogo_log.c pogo_keys.c pogo_scan.c pogo_touch.c pogo_button.c pogo_diag.c)
OBJS=()
for f in "${SRCS[@]}"; do
  obj="$OUT/${f%.c}.obj"
  clang "${CFLAGS[@]}" -c "$DIR/$f" -o "$obj"
  OBJS+=("$obj")
done

lld-link \
  /DRIVER:WDM \
  /SUBSYSTEM:NATIVE,10.0 \
  /ENTRY:FxDriverEntry \
  /NODEFAULTLIB \
  /MACHINE:ARM64 \
  /DYNAMICBASE \
  /TSAWARE:NO \
  /Brepro \
  /MAP:"$OUT/tb710pogo.map" \
  /OUT:"$OUT/tb710pogo.sys" \
  "${OBJS[@]}" \
  "$LIBDIR/wdfdriverentry.lib" \
  "$LIBDIR/wdfldr.lib" \
  "$LIBDIR/vhfkm.lib" \
  "$LIBDIR/ntoskrnl.lib" \
  "$LIBDIR/hal.lib" \
  "$LIBDIR/bufferoverflowfastfailk.lib" \
  "$LIBDIR/libcntpr.lib"

echo "built $OUT/tb710pogo.sys"
ls -la "$OUT/tb710pogo.sys"
llvm-objdump -p "$OUT/tb710pogo.sys" |
  grep -E "Machine|Subsystem|AddressOfEntryPoint|DLL Name" -A 1 || true
