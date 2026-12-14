#!/usr/bin/env python3
"""Generate nvt_fw_blob.h from your own device's novatek_nt36532_fw.bin."""
import os
import sys


def main() -> int:
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} /path/to/novatek_nt36532_fw.bin [out_header]", file=sys.stderr)
        return 1
    src = sys.argv[1]
    dst = sys.argv[2] if len(sys.argv) >= 3 else os.path.join(os.path.dirname(__file__), "nvt_fw_blob.h")
    data = open(src, "rb").read()
    with open(dst, "w", encoding="utf-8", newline="\n") as f:
        f.write(f"/* Auto-generated from {os.path.basename(src)} ({len(data)} bytes) */\n")
        f.write("#pragma once\n")
        f.write(f"#define NVT_FW_BLOB_SIZE {len(data)}u\n")
        f.write("static const unsigned char g_NvtFwBlob[NVT_FW_BLOB_SIZE] = {\n")
        for i in range(0, len(data), 16):
            row = ",".join(f"0x{b:02x}" for b in data[i : i + 16])
            f.write(f"  {row},\n")
        f.write("};\n")
    print(f"[OK] wrote {dst} ({len(data)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
