#!/usr/bin/env bash
# 把 p1_fix/*.aml 推到平板 /EFI/WOA/ACPI/（rootfs 普通文件，不碰分区/分区表）。
# 平板必须在 Arch 里（U-Boot 里没有 SSH）。旧表先备份成 *.p1bak，绝不删除。
set -euo pipefail

HOST="${TB_HOST:-alarm@<tablet-ip>}"
KEY="${TB_KEY:-$HOME/.ssh/id_tb710fu_agent}"
DIR="$(cd "$(dirname "$0")" && pwd)"
SSH=(ssh -i "$KEY" -T -o RequestTTY=no -o StrictHostKeyChecking=no
     -o UserKnownHostsFile=/dev/null -o ConnectTimeout=10)
SCP=(scp -i "$KEY" -T -o StrictHostKeyChecking=no
     -o UserKnownHostsFile=/dev/null -o ConnectTimeout=10)

echo "== 本地表 =="
sha256sum "$DIR"/FACP.aml "$DIR"/APIC.aml "$DIR"/GTDT.aml "$DIR"/DSDT.aml "$DIR"/FACS.aml

echo "== 推到 /tmp/woa-tables-20261128（先落临时区）=="
"${SSH[@]}" "$HOST" 'mkdir -p /tmp/woa-tables-20261128'
"${SCP[@]}" "$DIR"/FACP.aml "$DIR"/APIC.aml "$DIR"/GTDT.aml "$DIR"/DSDT.aml \
            "$DIR"/FACS.aml "$DIR"/APIC_cpu0_explicit_gicr.aml \
            "$HOST":/tmp/woa-tables-20261128/

echo "== 备份旧表 + 转正（严格大小写路径）=="
"${SSH[@]}" "$HOST" '
set -e
cd /EFI/WOA/ACPI
for f in FACP APIC GTDT DSDT FACS; do
  [ -f "$f.aml" ] && [ ! -f "$f.aml.p1bak" ] && cp -p "$f.aml" "$f.aml.p1bak"
done
cp /tmp/woa-tables-20261128/FACP.aml /tmp/woa-tables-20261128/APIC.aml \
   /tmp/woa-tables-20261128/GTDT.aml /tmp/woa-tables-20261128/DSDT.aml \
   /tmp/woa-tables-20261128/FACS.aml .
sha256sum FACP.aml APIC.aml GTDT.aml DSDT.aml FACS.aml
'

echo "== 双侧 sha 比对 =="
REMOTE=$("${SSH[@]}" "$HOST" 'cd /EFI/WOA/ACPI && sha256sum FACP.aml APIC.aml GTDT.aml DSDT.aml FACS.aml | cut -d" " -f1 | sort')
LOCAL=$(cd "$DIR" && sha256sum FACP.aml APIC.aml GTDT.aml DSDT.aml FACS.aml | cut -d" " -f1 | sort)
if [ "$REMOTE" = "$LOCAL" ]; then
  echo "OK: 5 张表双侧 sha256 完全一致"
else
  echo "FAIL: sha 不一致，停在这里，别重启"; exit 1
fi

echo
echo "下一步（串口，平板重启回 U-Boot shell）:"
echo "  python3 -I $DIR/hotfix_facp_serial.py /tmp/p1fix.log   # 在 aml install 之后"
