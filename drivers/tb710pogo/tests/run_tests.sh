#!/usr/bin/env bash
set -euo pipefail

DIR="$(cd "$(dirname "$0")" && pwd)"
PORT="$(cd "$DIR/.." && pwd)"

# Build first so these checks always apply to the current source.
bash "$PORT/build.sh"

# Reuse the T2d host protocol test (round-trip, corrupt checksum, parser).
clang -std=c11 -O1 -Wall -Wextra -DPOGO_HOST_TEST -I"$PORT" \
  "$PORT/pogo_proto.c" "$DIR/test_proto.c" -o "$PORT/out/test_proto"
"$PORT/out/test_proto"

# F-row translation derives from Arch keyboard.c.  Exercise payload offsets,
# star/0x398 mode toggle, F1..F9 mapping, F7 keyboard usage and busy guard.
clang -std=c11 -O1 -Wall -Wextra -Werror -DPOGO_HOST_TEST -I"$PORT" \
  "$PORT/pogo_keys.c" "$DIR/test_keys.c" -o "$PORT/out/test_keys"
"$PORT/out/test_keys"

# v1.0.0.5: strict ScanTime allocation must handle multiple contact
# transitions inside one 100 us QPC bucket and the 16-bit rollover.
clang -std=c11 -O1 -Wall -Wextra -Werror -DPOGO_HOST_TEST -I"$PORT" \
  "$PORT/pogo_scan.c" "$DIR/test_scan.c" -o "$PORT/out/test_scan"
"$PORT/out/test_scan"

# v1.0.0.10 restores canonical counted-release builder + follow-up builder.
clang -std=c11 -O1 -Wall -Wextra -Werror -DPOGO_HOST_TEST -I"$PORT" \
  "$PORT/pogo_touch.c" "$PORT/pogo_scan.c" "$DIR/test_touch_report.c" \
  -o "$PORT/out/test_touch_report"
"$PORT/out/test_touch_report"

clang -std=c11 -O1 -Wall -Wextra -Werror -DPOGO_HOST_TEST -I"$PORT" \
  "$PORT/pogo_touch.c" "$PORT/pogo_scan.c" "$DIR/test_followup.c" \
  -o "$PORT/out/test_followup"
"$PORT/out/test_followup"

# v1.0.0.8: batch-delivery 125Hz ScanTime reconstruction.
clang -std=c11 -O1 -Wall -Wextra -Werror -DPOGO_HOST_TEST -I"$PORT" \
  "$PORT/pogo_scan.c" "$DIR/test_batch_timing.c" -o "$PORT/out/test_batch_timing"
"$PORT/out/test_batch_timing"

# v1.0.0.14: pure Button1/Button2 raw-bit debounce (30ms stable, tick commit).
clang -std=c11 -O1 -Wall -Wextra -Werror -DPOGO_HOST_TEST -I"$PORT" \
  "$PORT/pogo_button.c" "$DIR/test_button_debounce.c" -o "$PORT/out/test_button_debounce"
"$PORT/out/test_button_debounce"

python3 "$DIR/test_hid_descriptor.py"

# v1.0.0.10 source contract + deterministic pacing model (bridge FIFO/ticks).
python3 "$DIR/test_paced_bridge.py" "$PORT"

# Check the built PE structure without relying on Python packages in WSL.
SYS="$PORT/out/tb710pogo.sys"
echo "== PE imports =="
llvm-readobj --coff-imports "$SYS" | grep -E 'Name:' | sort -u
for timer_symbol in ExAllocateTimer ExSetTimer ExDeleteTimer; do
  if ! llvm-readobj --coff-imports "$SYS" | grep -qE "[[:space:]]${timer_symbol}[[:space:]]"; then
    echo "FAIL: high-resolution timer import $timer_symbol missing" >&2
    exit 1
  fi
  echo "  OK timer import $timer_symbol"
done
if llvm-readobj --coff-imports "$SYS" | grep -qiE 'HidRegisterMinidriver|hidclass'; then
  echo "FAIL: old HID minidriver import is still present" >&2
  exit 1
fi
if llvm-readobj --coff-imports "$SYS" | grep -qiE 'VHF\.sys'; then
  echo "FAIL: unexpected dynamic VHF.sys import (vhfkm.lib should be static)" >&2
  exit 1
fi
echo "== linked symbols =="
for s in FxDriverEntry VhfCreate VhfStart VhfReadReportSubmit VhfDelete; do
  if ! grep -qE "[[:space:]]${s}[[:space:]]" "$PORT/out/tb710pogo.map"; then
    echo "FAIL: $s missing from link map" >&2
    exit 1
  fi
  echo "  OK $s"
done
echo "ALL BUILD/IMPORT/MAP CHECKS PASSED"
