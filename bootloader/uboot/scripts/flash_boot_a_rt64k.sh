#!/bin/bash
# TB710FU boot_a flash: rt64k (Runtime Services 64KiB alignment) image
# stage1 = verify + full backup with gate check; stage2 = dd + readback
set -euo pipefail

IMG=/home/alarm/boot_uefi_woa_acpi_p1_rt64k-20261128.img
DEV=/dev/disk/by-partlabel/boot_a
EXPECT_IMG_SHA=66bc5f0b3db973740a1fe007042cdf0bc9ed51fc19cf61073fcd96899a0dde24
GATE_SHA=d90e7e7ca5163cf6effdff3d0269c2aa829cad902750679226d6444bfe679353
BK=/home/alarm/boot_a-backup-rt64k.img

case "${1:-}" in
stage1)
  echo "== [1] image sha"
  echo "$EXPECT_IMG_SHA  $IMG" | sha256sum -c -
  echo "== [2] device resolve"
  rd=$(readlink -f "$DEV")
  echo "$DEV -> $rd"
  [[ "$rd" == */sde11 ]] || { echo "FATAL: expect sde11, got $rd"; exit 2; }
  echo "== [3] full 96MiB backup"
  dd if="$DEV" of="$BK" bs=4M status=none
  sync
  echo "== [4] backup gate (must be memdbg d90e7e7c)"
  echo "$GATE_SHA  $BK" | sha256sum -c - || { echo "FATAL: backup gate mismatch"; exit 3; }
  ls -la "$BK"
  echo "STAGE1-OK backup=$BK gate=$GATE_SHA"
  ;;
stage2)
  echo "== [5] image sha recheck"
  echo "$EXPECT_IMG_SHA  $IMG" | sha256sum -c -
  echo "== [6] dd flash"
  dd if="$IMG" of="$DEV" bs=4M conv=fsync status=none
  sync
  echo "== [7] readback verify"
  dd if="$DEV" of=/tmp/rt64k-readback.img bs=4M status=none
  cmp -n "$(stat -c%s "$IMG")" "$IMG" /tmp/rt64k-readback.img && echo READBACK-OK
  echo "$EXPECT_IMG_SHA  /tmp/rt64k-readback.img" | sha256sum -c -
  rm -f /tmp/rt64k-readback.img
  echo "STAGE2-OK"
  ;;
*)
  echo "usage: $0 stage1|stage2"
  exit 1
  ;;
esac
