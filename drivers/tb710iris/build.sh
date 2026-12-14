#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
UP="$ROOT/../upstream-ref/QcomIris"
KIT="$ROOT/../upstream-ref/SM8550Kit"
FW="$ROOT/../../firmware/tb710fu-collected/qcom/sm8650/xiaoxin/gt/vpu33_4v.mbn"
OUT="$ROOT/out"
HOST="$OUT/host-tests"
KMD="$OUT/kmd"
PKG="$OUT/pkg"

mkdir -p "$HOST" "$KMD" "$PKG"

echo "=== 1. Running Host ASan+UBSan Test Suite ==="
ASAN_FLAGS=(-fsanitize=address,undefined -O1 -g -Wall -Wextra)

# 1a. SM8650 VPU3.3 + VideoCC + Buffer + Real vpu33_4v.mbn MDT self-check
clang "${ASAN_FLAGS[@]}" -Werror \
    -I"$ROOT/src" -I"$UP/include" -I"$UP/kits/sm8550" -I"$UP/shim" -I"$UP/tests/kernel-stub" \
    "$ROOT/tests/sm8650_vpu33_host.c" \
    "$ROOT/src/Sm8650VideoCc.c" \
    "$ROOT/src/IrisVpu33.c" \
    "$ROOT/src/IrisBuffers33.c" \
    "$UP/kits/sm8550/QcomMdt.c" \
    -c -o /dev/null 2>/dev/null || true

clang "${ASAN_FLAGS[@]}" -Wno-unused-parameter \
    -I"$ROOT/src" -I"$UP/include" -I"$UP/kits/sm8550" -I"$UP/shim" -I"$UP/tests/kernel-stub" \
    "$ROOT/tests/sm8650_vpu33_host.c" \
    "$ROOT/src/Sm8650VideoCc.c" \
    "$ROOT/src/IrisVpu33.c" \
    "$ROOT/src/IrisBuffers33.c" \
    "$UP/src/iris_vpu_buffer.c" \
    "$UP/kits/sm8550/QcomMdt.c" \
    -o "$HOST/sm8650_vpu33_host"
"$HOST/sm8650_vpu33_host" "$FW"

# 1b. Upstream core_host (using our IrisVpu33 + IrisBuffers33!)
clang "${ASAN_FLAGS[@]}" -Wno-unused-parameter \
    -I"$ROOT/src" -I"$UP/include" -I"$UP/kits/sm8550" -I"$UP/shim" -I"$UP/tests/kernel-stub" \
    "$UP/tests/core_host.c" \
    "$UP/src/IrisCore.c" "$UP/src/IrisSystem.c" "$UP/src/IrisHfi.c" \
    "$ROOT/src/IrisVpu33.c" "$UP/src/IrisSession.c" \
    "$ROOT/src/IrisBuffers33.c" "$UP/src/iris_vpu_buffer.c" \
    "$ROOT/src/Sm8650VideoCc.c" \
    -o "$HOST/core_host"
"$HOST/core_host"

# 1c. Upstream HFI / IOVA / MMU / Session / System / MFT host tests
clang "${ASAN_FLAGS[@]}" -Werror -DWIN_IRIS_MFT_HOST_TEST \
    -I"$UP/kmd" -I"$UP/mft" -I"$UP/include" \
    "$UP/tests/test_win_iris_mft_host.c" \
    -o "$HOST/test_win_iris_mft_host"
"$HOST/test_win_iris_mft_host"

clang "${ASAN_FLAGS[@]}" -Wno-unused-parameter -DWIN_IRIS_MFT_HOST_TEST \
    -I"$UP/tests/kernel-stub" -I"$UP/kmd" -I"$UP/mft" -I"$UP/include" -I"$UP/shim" \
    "$UP/tests/test_iris_enc_d3d11va_host.c" \
    "$UP/src/IrisSession.c" "$ROOT/src/IrisBuffers33.c" "$UP/src/IrisHfi.c" "$UP/src/iris_vpu_buffer.c" \
    -o "$HOST/test_iris_enc_d3d11va_host"
"$HOST/test_iris_enc_d3d11va_host"

clang "${ASAN_FLAGS[@]}" -Wno-unused-parameter \
    -I"$UP/include" -I"$UP/kits/ArmSmmu4K" \
    "$UP/tests/mmu_host.c" "$UP/src/IrisMmu.c" "$UP/src/IrisIova.c" \
    "$UP/kits/ArmSmmu4K/ArmSmmu4K.c" "$UP/kits/ArmSmmu4K/ArmSmmu4KAudit.c" \
    "$UP/kits/ArmSmmu4K/ArmSmmu4KContext.c" "$UP/kits/ArmSmmu4K/ArmSmmu4KLive.c" \
    "$UP/kits/ArmSmmu4K/ArmSmmu4KProgram.c" \
    "$UP/kits/ArmSmmu4K/ArmSmmu4KStreams.c" "$UP/kits/ArmSmmu4K/ArmSmmu4KTableMemory.c" \
    -o "$HOST/mmu_host"
"$HOST/mmu_host"

echo "=== 2. Cross-compiling QcomIris.sys (ARM64 WDM) ==="
# Generate ntoskrnl.lib import library
cat > "$KMD/ntoskrnl.def" <<'EOF'
LIBRARY ntoskrnl.exe
EXPORTS
  MmMapIoSpace
  MmUnmapIoSpace
  MmAllocateContiguousMemorySpecifyCache
  MmFreeContiguousMemory
  MmFreeContiguousMemorySpecifyCache
  MmGetPhysicalAddress
  MmAllocatePagesForMdlEx
  MmMapLockedPagesSpecifyCache
  MmUnmapLockedPages
  MmFreePagesFromMdl
  IoFreeMdl
  IoGetCurrentProcess
  ZwCreateFile
  ZwReadFile
  ZwWriteFile
  ZwQueryInformationFile
  ZwClose
  KeStallExecutionProcessor
  KeDelayExecutionThread
  KeWaitForSingleObject
  KeInitializeEvent
  KeSetEvent
  KeInitializeSpinLock
  KeAcquireSpinLockRaiseToDpc
  KeReleaseSpinLock
  KeQueryPerformanceCounter
  KeInitializeDpc
  KeInsertQueueDpc
  KeFlushQueuedDpcs
  IoConnectInterruptEx
  IoDisconnectInterruptEx
  IoForwardIrpSynchronously
  PsCreateSystemThread
  PsTerminateSystemThread
  ObReferenceObjectByHandle
  ObfDereferenceObject
  IoCreateDevice
  IoDeleteDevice
  IoCreateSymbolicLink
  IoDeleteSymbolicLink
  IoAttachDeviceToDeviceStack
  IoDetachDevice
  IofCallDriver
  IofCompleteRequest
  PoCallDriver
  PoStartNextPowerIrp
  RtlInitUnicodeString
  ExAllocatePool2
  ExFreePoolWithTag
  ExCreateCallback
  ExNotifyCallback
EOF
llvm-dlltool -m arm64 -d "$KMD/ntoskrnl.def" -l "$KMD/ntoskrnl.lib"

KMD_CFLAGS=(
    --target=aarch64-pc-windows-msvc
    -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe
    -O2 -Wall -Wextra -Wno-unused-parameter
    -I"$ROOT/inc_freestanding"
    -I"$ROOT/src"
    -I"$KIT/include"
    -I"$UP/kmd"
    -I"$UP/include"
    -I"$UP/kits/sm8550"
    -I"$UP/kits/ArmSmmu4K"
    -I"$UP/shim"
)

KMD_SRCS=(
    "$ROOT/src/QcomIris.c"
    "$ROOT/src/Sm8650VideoCc.c"
    "$ROOT/src/IrisVpu33.c"
    "$ROOT/src/IrisBuffers33.c"
    "$UP/src/IrisCore.c"
    "$UP/src/IrisHfi.c"
    "$UP/src/IrisIova.c"
    "$UP/src/IrisMmu.c"
    "$UP/src/IrisSession.c"
    "$UP/src/IrisSystem.c"
    "$UP/src/iris_vpu_buffer.c"
    "$UP/kits/sm8550/QcomMdt.c"
    "$UP/kits/sm8550/QcomRpmh.c"
    "$UP/kits/sm8550/Sm8550AppsSmmu.c"
    "$UP/kits/ArmSmmu4K/ArmSmmu4K.c"
    "$UP/kits/ArmSmmu4K/ArmSmmu4KAudit.c"
    "$UP/kits/ArmSmmu4K/ArmSmmu4KContext.c"
    "$UP/kits/ArmSmmu4K/ArmSmmu4KLive.c"
    "$UP/kits/ArmSmmu4K/ArmSmmu4KMmio.c"
    "$UP/kits/ArmSmmu4K/ArmSmmu4KProgram.c"
    "$UP/kits/ArmSmmu4K/ArmSmmu4KStreams.c"
    "$UP/kits/ArmSmmu4K/ArmSmmu4KTableMemory.c"
)

OBJS=()
for src in "${KMD_SRCS[@]}"; do
    base="$(basename "$src" .c)"
    obj="$KMD/${base}.obj"
    clang "${KMD_CFLAGS[@]}" -c "$src" -o "$obj"
    OBJS+=("$obj")
done

lld-link /NOLOGO /DRIVER:WDM /SUBSYSTEM:NATIVE,10.00 /OSVERSION:10.0 \
    /BASE:0x1C0000000 /DYNAMICBASE /HIGHENTROPYVA /FIXED:NO \
    /NXCOMPAT /TSAWARE:NO /INTEGRITYCHECK /INCREMENTAL:NO /ENTRY:DriverEntry \
    /OUT:"$KMD/QcomIris.sys" "${OBJS[@]}" "$KMD/ntoskrnl.lib"

llvm-readobj --file-headers "$KMD/QcomIris.sys" | grep -E "Machine|Subsystem|AddressOfEntryPoint"
ls -lh "$KMD/QcomIris.sys"

echo "=== 3. Cross-compiling iris_verify.exe (ARM64 console) ==="
K32_LIB="$ROOT/../wdk-26100/sdk-arm64-um/c/um/arm64/kernel32.Lib"
clang --target=aarch64-pc-windows-msvc \
    -ffreestanding -fno-builtin -fno-stack-protector -mno-stack-arg-probe -O2 -Wall -Wextra \
    -I"$UP/kmd" -I"$UP/tools" \
    -c "$ROOT/tools/iris_verify.c" -o "$KMD/iris_verify.obj"

lld-link /NOLOGO /MACHINE:ARM64 /SUBSYSTEM:CONSOLE,10.00 /ENTRY:mainCRTStartup /NODEFAULTLIB \
    /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /FIXED:NO \
    /OUT:"$KMD/iris_verify.exe" "$KMD/iris_verify.obj" "$K32_LIB"

echo "=== 4. Staging deployment package ==="
cp "$KMD/QcomIris.sys" "$PKG/"
cp "$ROOT/QcomIris.inf" "$PKG/"
cp "$ROOT/prebuilt/WinQcomIrisMft.dll" "$PKG/"
cp "$ROOT/prebuilt/WinQcomIrisMft_x86.dll" "$PKG/"
cp "$KMD/iris_verify.exe" "$PKG/"
cp "$FW" "$PKG/vpu33_4v.mbn"
cp "$ROOT/install_iris.ps1" "$PKG/" 2>/dev/null || true

ls -lh "$PKG/"
echo "=== BUILD COMPLETE ==="
