#!/usr/bin/env python3
"""Convert U-Boot `md.b` raw dumps into clean text (trim after end-of-log)."""
import re, sys

def md_b_to_bytes(path: str) -> bytes:
    mem = bytearray()
    for line in open(path, encoding='utf-8', errors='replace'):
        m = re.match(r'^[0-9a-f]+: ((?:[0-9a-f]{2} ?){1,16})', line)
        if m:
            mem += bytes.fromhex(m.group(1))
    return bytes(mem)

def trim_log(buf: bytes) -> bytes:
    # keep everything before the first 64-byte all-zero line
    for i in range(0, len(buf), 64):
        chunk = buf[i:i+64]
        if i > 0 and chunk == b'\x00' * len(chunk):
            return buf[:i]
    return buf

if __name__ == '__main__':
    src, dst = sys.argv[1], sys.argv[2]
    buf = md_b_to_bytes(src)
    out = trim_log(buf)
    # strip trailing whitespace-only padding, keep NUL->nothing
    text = out.rstrip(b'\x00').decode('utf-8', 'replace').rstrip()
    with open(dst, 'w', encoding='utf-8') as f:
        f.write(text + '\n')
    print(f"{src}: {len(buf)} bytes raw -> {dst}: {len(text)} chars")
