#!/usr/bin/env bash
set -euo pipefail

ROOT="/run/media/asus/Work/PadProGT/uefi-uboot"
UBOOT="$ROOT/src/u-boot"

cd "$UBOOT"
make -j"$(nproc)" \
  ARCH=arm \
  CROSS_COMPILE=aarch64-linux-gnu- \
  CC=clang \
  HOSTCC=gcc \
  LD="ld.lld --no-check-sections" \
  AR=llvm-ar \
  NM=llvm-nm \
  OBJCOPY=llvm-objcopy \
  OBJDUMP=llvm-objdump \
  STRIP=llvm-strip \
  KCFLAGS="-fintegrated-as -Wno-deprecated-non-prototype -fno-stack-protector -mstrict-align -mbranch-protection=none" \
  KAFLAGS="-fintegrated-as" \
  u-boot.bin u-boot-nodtb.bin u-boot.dtb

python3 "$ROOT/scripts/pack_uboot_bootimg.py" \
  --uboot "$UBOOT/u-boot.bin" \
  --out "$ROOT/out/boot_uefi_uboot.img"
