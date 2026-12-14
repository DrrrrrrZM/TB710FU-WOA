#!/usr/bin/env bash
# TB710FU Stage-A: Direct-fastboot Windows 11 bootstrap (NO WinPE)
# Flashes: boot_a (U-Boot + woa_prep) + misc (zero) + super (10.5 MiB ESP) + userdata (28 GiB NTFS sparse)
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
BOOT_IMG="/run/media/asus/Work/PadProGT/uefi-uboot/out/boot_uefi_uboot.img"
MISC_IMG="/run/media/asus/Work/PadProGT/out-woa/tb710fu-woa-uefi-20261211/images/misc_zero.img"
ESP_IMG="$DIR/super_esp.img"
WIN_IMG="$DIR/win11_bootstrap_userdata.img"
FB="${FASTBOOT:-fastboot}"

for f in "$BOOT_IMG" "$MISC_IMG" "$ESP_IMG" "$WIN_IMG"; do
    [ -f "$f" ] || { echo "[ERROR] Missing: $f"; exit 1; }
done

DEVS="$($FB devices | awk 'NF>=2 && $1!="no" {print $1}' | sort -u)"
N=$(printf '%s\n' "$DEVS" | grep -c . || true)
[ "$N" -eq 1 ] || { echo "[ERROR] 需要恰好 1 台 fastboot 设备，当前 $N 台"; exit 1; }
SERIAL="$DEVS"
FBSEL=()
case "$SERIAL" in ''|*\?*) ;; *) FBSEL=(-s "$SERIAL") ;; esac

echo "设备: $SERIAL"
SZ="$($FB "${FBSEL[@]}" getvar partition-size:super 2>&1 | awk -F': *' '/partition-size:super/{print $2; exit}')"
echo "super 大小: ${SZ:-unknown}"
[ -n "$SZ" ] && [ "$SZ" != "0x0" ] && [ "$SZ" != "0" ] || { echo "[ERROR] 当前不是可写 ABL fastboot（请在关机态按 音量减+电源 进入原厂 fastboot）"; exit 1; }

echo ""
echo "即将直接刷入 Stage-A 母盘（纯 fastboot，不经过 WinPE，会清空 super 和 userdata）："
echo "  [1/5] set_active a"
echo "  [2/5] flash misc"
echo "  [3/5] flash boot_a   (U-Boot + woa_prep)"
echo "  [4/5] flash super    (10.5 MiB 精简 ESP + Mu + BCD)"
echo "  [5/5] flash userdata (预配置 Win11 + 空密码 Administrator + 14 项驱动自动安装)"
read -r -p "确认请输入大写 YES: " ans
[ "$ans" = "YES" ] || { echo "已取消"; exit 0; }

"$FB" "${FBSEL[@]}" set_active a || true
"$FB" "${FBSEL[@]}" flash misc "$MISC_IMG"
"$FB" "${FBSEL[@]}" flash boot_a "$BOOT_IMG"
"$FB" "${FBSEL[@]}" flash super "$ESP_IMG"
"$FB" "${FBSEL[@]}" flash userdata "$WIN_IMG"
"$FB" "${FBSEL[@]}" reboot || true

echo ""
echo "=== Stage-A 刷入完成！==="
echo "平板将直接启动进入 Windows 11（跳过 WinPE 与 OOBE）："
echo "  1. 首次自动进桌面后会自动安装全部 14 项驱动并自动重启一次；"
echo "  2. 重启回桌面后检查触控/Wi-Fi/背光/音频/蓝牙/传感器均正常；"
echo "  3. 双击桌面上的 SEAL_AND_SHUTDOWN.bat 执行 CompactOS 瘦身 + 清理 + 自动关机；"
echo "  4. 关机后进 fastboot，我们把母盘抓回来封成最终分发包！"
