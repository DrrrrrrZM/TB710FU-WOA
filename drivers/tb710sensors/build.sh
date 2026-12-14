#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
WDK="${WDK_ROOT:-/run/media/asus/Work/PadProGT/work/woa-drivers/wdk-26100/c}"
VER="$(ls "$WDK/Include" | grep '^10\.' | head -n 1)"
CC="${WIN_CC:-clang}"
LLD="${WIN_LLD:-lld-link}"
SRC="$ROOT/src"
OUT="$ROOT/out"

mkdir -p "$OUT"
rm -f "$OUT"/*.obj "$OUT/tb710sensors.sys"

CFLAGS=(
  --target=aarch64-pc-windows-msvc
  -std=c11
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.38
  -D_ARM64_=1 -DARM64 -D_WIN64 -D_KERNEL_MODE
  -DNTDDI_VERSION=0x0A00000F -D_WIN32_WINNT=0x0A00
  -DPOOL_ZERO_DOWN_LEVEL_SUPPORT=1 -D_NO_CRT_STDIO_INLINE
  -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe
  -O2 -Wall -Wextra -Wno-unknown-pragmas -Wno-microsoft-anon-tag -Wno-pragma-pack
  -Wno-missing-field-initializers -Wno-unused-parameter -Wno-ignored-attributes
  -Wno-incompatible-pointer-types-discards-qualifiers
  -I"$SRC"
  -ivfsoverlay "$WDK/../vfs.json"
  -isystem "$WDK/Include/$VER/km"
  -isystem "$WDK/Include/$VER/shared"
  -isystem "$WDK/Include/$VER/km/crt"
)

"$CC" "${CFLAGS[@]}" -c "$SRC/tb710sensors.c" -o "$OUT/tb710sensors.obj"

"$LLD" /NOLOGO /DRIVER:WDM /SUBSYSTEM:NATIVE,10.00 /OSVERSION:10.0 \
  /MACHINE:ARM64 /DYNAMICBASE /HIGHENTROPYVA /FIXED:NO /NXCOMPAT \
  /TSAWARE:NO /INTEGRITYCHECK /RELEASE /INCREMENTAL:NO /OPT:REF /OPT:ICF \
  /NODEFAULTLIB /ENTRY:DriverEntry \
  /OUT:"$OUT/tb710sensors.sys" \
  "$OUT/tb710sensors.obj" \
  "$WDK/Lib/$VER/km/ARM64/hidclass.lib" \
  "$WDK/Lib/$VER/km/ARM64/ntoskrnl.lib" \
  "$WDK/Lib/$VER/km/ARM64/hal.lib" \
  "$WDK/Lib/$VER/km/ARM64/libcntpr.lib" \
  "$WDK/Lib/$VER/km/ARM64/bufferoverflowfastfailk.lib"

cp "$ROOT/tb710sensors.inf" "$OUT/tb710sensors.inf"
if [ -f "$ROOT/install_sensors.ps1" ]; then
  cp "$ROOT/install_sensors.ps1" "$OUT/install_sensors.ps1"
fi

python3 - "$OUT/tb710sensors.sys" << 'PY'
import sys, struct, hashlib
p = sys.argv[1]
d = open(p, "rb").read()
pe = struct.unpack_from("<I", d, 0x3c)[0]
mach = struct.unpack_from("<H", d, pe+4)[0]
sub = struct.unpack_from("<H", d, pe+24+68)[0]
print(f"[OK] {p}: {len(d):,} B | mach=0x{mach:04x} sub={sub} | sha256={hashlib.sha256(d).hexdigest()}")
assert mach == 0xaa64 and sub == 1
PY
