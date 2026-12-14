#!/usr/bin/env bash
set -euo pipefail

WORK=/tmp/shrink-build
ROOT="$WORK/root"
rm -rf "$WORK"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/lib" "$ROOT/lib" "$ROOT/etc"

copy_bin_and_libs() {
    local bin="$1"
    cp -aL "$bin" "$ROOT$bin"
    ldd "$bin" | awk '{
        if ($2 == "=>" && $3 ~ /^\//) print $3;
        else if ($1 ~ /^\//) print $1;
    }' | sort -u | while read -r lib; do
        mkdir -p "$ROOT$(dirname "$lib")"
        cp -aL "$lib" "$ROOT$lib"
    done
}

for b in /usr/bin/e2fsck /usr/bin/resize2fs /usr/bin/sgdisk /usr/bin/blockdev; do
    copy_bin_and_libs "$b"
done

# Ensure dynamic linker is reachable at /lib/ld-linux-aarch64.so.1
if [ -f "$ROOT/usr/lib/ld-linux-aarch64.so.1" ] && [ ! -f "$ROOT/lib/ld-linux-aarch64.so.1" ]; then
    cp -aL "$ROOT/usr/lib/ld-linux-aarch64.so.1" "$ROOT/lib/ld-linux-aarch64.so.1"
fi

echo "=== Verifying binaries inside chroot ==="
chroot "$ROOT" /usr/bin/e2fsck -V
chroot "$ROOT" /usr/bin/sgdisk --version
chroot "$ROOT" /usr/bin/blockdev --version

cat > "$ROOT/shrink.sh" << 'EOF'
#!/bin/busybox sh
/bin/busybox --install -s /bin
mount -t proc proc /proc
mount -t sysfs sys /sys
mount -t devtmpfs dev /dev 2>/dev/null
mkdir -p /mnt/woa /mnt/arch

say() {
    echo "$*" > /dev/tty0 2>/dev/null || true
    echo "$*" >> "$LOG" 2>/dev/null || true
}

LOG=/tmp/shrink.log
echo "=== TB710FU Offline Shrink Start ===" > /dev/tty0 2>/dev/null || true

n=0
while [ $n -lt 15 ]; do
    [ -b /dev/sda14 ] && [ -b /dev/sda8 ] && break
    sleep 1
    n=$((n + 1))
done

if mount -t vfat /dev/sda8 /mnt/woa; then
    mkdir -p /mnt/woa/WIN11
    LOG=/mnt/woa/WIN11/shrink.log
fi
echo "=== TB710FU Offline Shrink Start (wait=${n}s) ===" > "$LOG"
say "=== TB710FU Offline Shrink sda14->22GiB + Create sda15(win11 192.7GiB) ==="

revert_loader() {
    mkdir -p /mnt/arch
    if mount -t ext4 /dev/sda14 /mnt/arch >> "$LOG" 2>&1; then
        if [ -f /mnt/arch/loader/loader.conf.bak-shrink ]; then
            cp /mnt/arch/loader/loader.conf.bak-shrink /mnt/arch/loader/loader.conf
        fi
        rm -f /mnt/arch/loader/entries/shrink.conf /mnt/arch/boot/shrink.cpio.gz
        sync
        umount /mnt/arch
        say "Reverted systemd-boot loader.conf cleanly."
    else
        say "WARNING: could not mount sda14 to revert loader.conf!"
    fi
}

if grep -q sda14 /proc/mounts; then
    say "ABORT: sda14 is mounted!"
    sync
    umount /mnt/woa 2>/dev/null || true
    sleep 3
    reboot -f
fi

say "[1/5] Running e2fsck -f -y /dev/sda14..."
/usr/bin/e2fsck -f -y /dev/sda14 >> "$LOG" 2>&1
rc=$?
say "e2fsck rc=$rc"
if [ "$rc" -gt 1 ]; then
    say "ABORT: e2fsck failed (rc=$rc), GPT untouched!"
    revert_loader
    sync
    umount /mnt/woa 2>/dev/null || true
    sleep 5
    reboot -f
fi

say "[2/4] Shrinking ext4 /dev/sda14 to EXACT 5767168 4K blocks (22.00 GiB)..."
/usr/bin/resize2fs /dev/sda14 5767168 >> "$LOG" 2>&1
rc=$?
say "resize2fs shrink rc=$rc"
if [ "$rc" -ne 0 ]; then
    say "ABORT: resize2fs shrink failed (rc=$rc), GPT untouched!"
    revert_loader
    sync
    umount /mnt/woa 2>/dev/null || true
    sleep 5
    reboot -f
fi

say "[2.5/4] Verifying shrunk ext4 with e2fsck -f -y..."
/usr/bin/e2fsck -f -y /dev/sda14 >> "$LOG" 2>&1
rc=$?
say "post-shrink e2fsck rc=$rc"
if [ "$rc" -gt 1 ]; then
    say "ABORT: post-shrink e2fsck failed (rc=$rc), GPT untouched!"
    revert_loader
    sync
    umount /mnt/woa 2>/dev/null || true
    sleep 5
    reboot -f
fi

say "[3/4] Updating GPT: p14 userdata=22GiB (5105064..10872231), p15 win11=192.7GiB (10872320..61390842)..."
/usr/bin/sgdisk \
    -d 14 \
    -n 14:5105064:10872231 \
    -t 14:1B81E7E6-F50D-419B-A739-2AEEF8DA3335 \
    -u 14:FCC7C2A7-013A-AF51-1E11-DFC629CB2447 \
    -c 14:userdata \
    -n 15:10872320:61390842 \
    -t 15:0700 \
    -c 15:win11 \
    /dev/sda >> "$LOG" 2>&1
rc=$?
say "sgdisk rc=$rc"
if [ "$rc" -ne 0 ]; then
    say "ERROR: sgdisk failed rc=$rc!"
    revert_loader
    sync
    umount /mnt/woa 2>/dev/null || true
    sleep 5
    reboot -f
fi

/usr/bin/sgdisk -p /dev/sda >> "$LOG" 2>&1

say "[4/4] Restoring loader.conf and rebooting (NO post-sgdisk resize2fs!)..."
revert_loader
sync
umount /mnt/woa 2>/dev/null || true
say "=== SHRINK + CREATE p15 COMPLETE! Rebooting in 2s... ==="
sleep 2
echo 1 > /proc/sys/kernel/sysrq 2>/dev/null || true
echo b > /proc/sysrq-trigger 2>/dev/null || reboot -f
EOF
chmod 0755 "$ROOT/shrink.sh"

(cd "$ROOT" && find . -print0 | cpio --null -ov --format=newc 2>/dev/null | gzip -9 > /boot/shrink.cpio.gz)
ls -lh /boot/shrink.cpio.gz

# Back up loader.conf and install one-shot shrink.conf
if [ ! -f /loader/loader.conf.bak-shrink ]; then
    cp /loader/loader.conf /loader/loader.conf.bak-shrink
fi
cat > /loader/entries/shrink.conf << 'EOF'
title      TB710FU Offline Shrink sda14 (22GiB) + Create sda15 (Win11)
linux      /boot/Image
initrd     /boot/shrink.cpio.gz
devicetree /boot/sm8650-lenovo-tb710fu.dtb
options    console=tty0 loglevel=7 clk_ignore_unused pd_ignore_unused regulator_ignore_unused rdinit=/shrink.sh androidboot.slot_suffix=_a
EOF

cat > /loader/loader.conf << 'EOF'
default shrink.conf
timeout 1
console-mode max
editor yes
EOF

# Also make sure loader.conf.bak-shrink boots arch.conf by default so Rescue Arch comes up cleanly
sed -i 's/^default .*/default arch.conf/' /loader/loader.conf.bak-shrink

sync
echo "=== shrink.cpio.gz + shrink.conf staged and verified! ==="
cat /loader/loader.conf
cat /loader/entries/shrink.conf
