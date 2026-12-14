#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "$0")" && pwd)"
WDK="/run/media/asus/Work/PadProGT/work/woa-drivers/wdk-26100/c"
SDK="/run/media/asus/Work/PadProGT/work/woa-drivers/wdk-26100/sdk-arm64-um/c"
VER="10.0.26100.0"
OUT="$ROOT/out"
mkdir -p "$OUT"

CFLAGS=(
  --target=aarch64-pc-windows-msvc
  -fms-extensions -fms-compatibility -fms-compatibility-version=19.38
  -D_ARM64_ -DARM64 -D_WIN64 -DUNICODE -D_UNICODE
  -fno-stack-protector -mno-stack-arg-probe
  -O2 -Wall -Wextra -Wno-unknown-pragmas -Wno-unused-parameter -Wno-missing-braces
  -I"$ROOT/src"
  -ivfsoverlay "$WDK/../vfs.json"
  -isystem "$WDK/Include/$VER/um"
  -isystem "$WDK/Include/$VER/shared"
  -isystem "$WDK/Include/$VER/km/crt"
  -isystem "$WDK/Include/$VER/ucrt"
)

clang "${CFLAGS[@]}" -c "$ROOT/src/tb710face_svc.c" -o "$OUT/tb710face_svc.obj"
lld-link /NOLOGO /SUBSYSTEM:CONSOLE /MACHINE:ARM64 /NODEFAULTLIB /ENTRY:mainCRTStartup /STACK:0x100000,0x40000 \
  /OUT:"$OUT/tb710face_svc.exe" \
  "$OUT/tb710face_svc.obj" \
  "$SDK/um/arm64/kernel32.Lib" "$SDK/um/arm64/User32.Lib" "$SDK/um/arm64/AdvAPI32.Lib" \
  "$SDK/um/arm64/shell32.lib" "$SDK/um/arm64/Ole32.Lib" "$SDK/um/arm64/Secur32.Lib" \
  "$SDK/um/arm64/Mf.lib" "$SDK/um/arm64/Mfplat.lib" "$SDK/um/arm64/mfreadwrite.lib" "$SDK/um/arm64/mfuuid.lib" \
  "$SDK/um/arm64/Uuid.Lib" "$SDK/um/arm64/ntdll.lib" "$SDK/ucrt/arm64/ucrt.lib"

clang "${CFLAGS[@]}" -c "$ROOT/src/tb710face_cp.c" -o "$OUT/tb710face_cp.obj"
lld-link /NOLOGO /DLL /MACHINE:ARM64 /NODEFAULTLIB /ENTRY:DllMain \
  /DEF:"$ROOT/src/tb710face_cp.def" \
  /OUT:"$OUT/tb710face_cp.dll" \
  "$OUT/tb710face_cp.obj" \
  "$SDK/um/arm64/kernel32.Lib" "$SDK/um/arm64/User32.Lib" "$SDK/um/arm64/AdvAPI32.Lib" \
  "$SDK/um/arm64/Ole32.Lib" "$SDK/um/arm64/Secur32.Lib" "$SDK/um/arm64/ShLwApi.Lib" \
  "$SDK/um/arm64/Uuid.Lib" "$SDK/um/arm64/ntdll.lib"

ls -lh "$OUT/tb710face_svc.exe" "$OUT/tb710face_cp.dll"
llvm-objdump -p "$OUT/tb710face_svc.exe" | grep -E 'Machine|DLL Name:'
llvm-objdump -p "$OUT/tb710face_cp.dll" | grep -E 'Machine|DLL Name:|DllGetClassObject|DllRegisterServer'
