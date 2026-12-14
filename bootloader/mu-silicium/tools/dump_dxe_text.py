#!/usr/bin/env python3
"""Dump the DXE text log (FrameBufferSerialPortLib) from DRAM via U-Boot.

The firmware writes DEBUG() text into 0x980010000..0x980020000 and keeps a
byte-offset write pointer at 0x98000C000.

Usage: python3 dump_dxe_text.py [out.bin]
"""
import sys
import os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from uboot_cmd import run

DBGTEXT_BASE = 0x980010000
DBGTEXT_END = 0x980020000
DBGTEXT_PTR = 0x98000C000


def parse_md(out):
    """Parse `md.b` / `md.w` output into raw bytes."""
    data = bytearray()
    for line in out.splitlines():
        line = line.strip()
        if not line:
            continue
        if ":" not in line:
            continue
        addr_part, _, rest = line.partition(":")
        if not addr_part.lower().startswith("98"):
            continue
        # md.b prints "<hex bytes>  <ascii>"
        hex_part = rest.split("  ")[0] if "  " in rest else rest
        hex_part = hex_part.replace(" ", "")
        if len(hex_part) % 2:
            hex_part = hex_part[:-1]
        try:
            data += bytes.fromhex(hex_part)
        except ValueError:
            continue
    return bytes(data)


def main():
    outfile = sys.argv[1] if len(sys.argv) > 1 else "captures/dxe-text-latest.bin"

    # 1. read the write pointer (byte offset into the log)
    ptr_out = run(f"md.l {DBGTEXT_PTR:#x} 1", 8)
    used = DBGTEXT_END - DBGTEXT_BASE
    print("---- write pointer ----")
    print(ptr_out.strip())
    for tok in ptr_out.replace(":", " ").split():
        if tok.startswith("0x") or len(tok) == 8:
            try:
                v = int(tok, 16)
            except ValueError:
                continue
            if 0 < v <= (DBGTEXT_END - DBGTEXT_BASE):
                used = v
                break
    print(f"used = {used} bytes (0x{used:x})")

    # 2. dump in 4 KiB chunks (md.b lines are short; keep each command small)
    total = bytearray()
    step = 0x1000
    off = 0
    while off < used:
        n = min(step, used - off)
        out = run(f"md.b {DBGTEXT_BASE + off:#x} {n:#x}", 12)
        chunk = parse_md(out)
        if not chunk:
            break
        total += chunk[:n]
        off += n
        if off % (16 * step) == 0:
            print(f"  ... {off}/{used}", flush=True)

    os.makedirs(os.path.dirname(outfile) or ".", exist_ok=True)
    with open(outfile, "wb") as f:
        f.write(total)
    print(f"---- wrote {len(total)} bytes to {outfile} ----")

    text = total.decode("utf-8", "replace")
    lines = [l for l in text.split("\n") if l.strip()]
    print(f"---- {len(lines)} lines ----")
    for l in lines:
        print(l)


if __name__ == "__main__":
    main()
