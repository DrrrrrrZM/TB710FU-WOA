#!/usr/bin/env python3
"""Read the [P1DBG] RAM log left by Mu SEC at 0x980000000 from the U-Boot shell.
Usage: python3 read_p1dbg_log.py
"""
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uboot_cmd import run

# Log buffer + end pointer slot
LOG_ADDR = "0x980000000"
END_ADDR = "0x980007FF0"

# Read up to 4KB of log (128 * 32 bytes via md.b)
out = run(f"md.b {LOG_ADDR} 0x1000", 10)
data = bytearray()
for line in out.splitlines():
    line = line.strip()
    if not line or "=>" in line or "md.b" in line:
        continue
    try:
        addr_part, hex_part = line.split(":", 1)
        hex_part = hex_part.replace(" ", "")
        # trailing ascii dump stripped: md.b prints ascii after two spaces
        hex_part = hex_part.split("  ")[0] if "  " in hex_part else hex_part
        data += bytes.fromhex(hex_part)
    except ValueError:
        continue

log = data.decode("ascii", "replace")
lines = [l for l in log.split("\n") if l.isprintable() and l.strip()]
print("---- [P1DBG] RAM log ({} lines) ----".format(len(lines)))
for l in lines:
    print(l)

# End pointer (how far the writer got)
out2 = run(f"md.l {END_ADDR} 1", 6)
print("---- end pointer ----")
print(out2.strip())
