#!/usr/bin/env bash
set -euo pipefail

# CI build for the TB710FU Adreno750 KMD.
# Requires ADRENO_WDK_WIN, ADRENO_WDK_VER and ADRENO_LLVM_DIR.
# Keep MSYS2 from rewriting MSVC-style switch arguments (e.g. /NOLOGO) into paths.
export MSYS2_ARG_CONV_EXCL='*'
ROOT="$(cd "$(dirname "$0")" && pwd)"
WDK_WIN="${ADRENO_WDK_WIN:?ADRENO_WDK_WIN is required}"
WDK_VER="${ADRENO_WDK_VER:?ADRENO_WDK_VER is required}"
SDK_SHARED_WIN="${ADRENO_SDK_SHARED_WIN:-C:/Program Files (x86)/Windows Kits/10/Include/$WDK_VER/shared}"
LLVM_DIR="${ADRENO_LLVM_DIR:?ADRENO_LLVM_DIR is required}"
CC_WIN="${LLVM_DIR}/bin/clang.exe"
LLD_WIN="${LLVM_DIR}/bin/ld.lld.exe"
SRC="$ROOT/src"
OUT="${1:-$ROOT/out}"

WDK_POSIX="$(cygpath -u "$WDK_WIN")"
CC_POSIX="$(cygpath -u "$CC_WIN")"
LLD_POSIX="$(cygpath -u "$LLD_WIN")"
if [ ! -d "$WDK_POSIX/Include/$WDK_VER/km" ]; then
    echo "WDK headers not found: $WDK_POSIX/Include/$WDK_VER/km" >&2
    exit 1
fi

SRC_WIN="$(cygpath -w "$SRC")"
OUT_WIN="$(cygpath -w "$OUT")"
ROOT_WIN="$(cygpath -w "$ROOT")"

mkdir -p "$OUT"
rm -f "$OUT"/*.obj "$OUT/Adreno750.sys" "$OUT/Adreno750.map" 2>/dev/null || true

CFLAGS=(
  --target=aarch64-pc-windows-msvc
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.38
  -D_ARM64_ -DARM64 -D_WIN64 -D_KERNEL_MODE -DNTDDI_VERSION=0x0A00000F
  -DPOOL_ZERO_DOWN_LEVEL_SUPPORT=1
  -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe
  -O2 -Wall -Wextra -Wno-unknown-pragmas -Wno-microsoft-anon-tag -Wno-pragma-pack
  -Wno-missing-field-initializers -Wno-unused-parameter -Wno-ignored-attributes
  -Wno-incompatible-pointer-types-discards-qualifiers
  -I"$SRC_WIN"
  -I"$ROOT_WIN"
  -isystem "$WDK_WIN/Include/$WDK_VER/km"
  -isystem "$WDK_WIN/Include/$WDK_VER/shared"
  -isystem "$SDK_SHARED_WIN"
  -isystem "$WDK_WIN/Include/$WDK_VER/km/crt"
)

if [ "${QSEED_ENABLE:-1}" = "0" ]; then
  CFLAGS+=(-DTB710_QSEED_ENABLE=0)
fi

for f in a740_sched.c ddi.c disp.c eng.c hw.c log.c msm.c; do
  echo "[CC] $f"
  "$CC_POSIX" "${CFLAGS[@]}" -c "$SRC_WIN/$f" -o "$OUT_WIN/${f%.c}.obj"
done
echo "[AS] smc_arm64.S"
"$CC_POSIX" --target=aarch64-pc-windows-msvc -c "$SRC_WIN/smc_arm64.S" -o "$OUT_WIN/smc_arm64.obj"

echo "[LD] Adreno750.sys"
"$LLD_POSIX" -flavor link /NOLOGO /DRIVER /SUBSYSTEM:NATIVE,10.00 /OSVERSION:10.0 \
  /BASE:0x1C0000000 /DYNAMICBASE /HIGHENTROPYVA /FIXED:NO /NXCOMPAT \
  /TSAWARE:NO /INTEGRITYCHECK /INCREMENTAL:NO /MERGE:.rdata=.text \
  /ENTRY:GsDriverEntry \
  /MAP:"$OUT_WIN/Adreno750.map" \
  /OUT:"$OUT_WIN/Adreno750.sys" \
  "$OUT_WIN"/*.obj \
  "$WDK_WIN/Lib/$WDK_VER/km/arm64/ntoskrnl.lib" \
  "$WDK_WIN/Lib/$WDK_VER/km/arm64/hal.lib" \
  "$WDK_WIN/Lib/$WDK_VER/km/arm64/displib.lib" \
  "$WDK_WIN/Lib/$WDK_VER/km/arm64/libcntpr.lib" \
  "$WDK_WIN/Lib/$WDK_VER/km/arm64/bufferoverflowfastfailk.lib"

echo "[OK] $OUT_WIN/Adreno750.sys"
