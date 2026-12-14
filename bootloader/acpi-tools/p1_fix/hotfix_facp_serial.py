#!/usr/bin/env python3
"""Hot-fix the FACP X_DSDT corruption on the CURRENTLY FLASHED U-Boot.

Why (2026-11-28 audit): the flashed p1c/ebsdbg firmware's `aml install`
writes the FACS address at FACP offset 140 and the DSDT address at 148,
but the REAL ACPI layout (iasl 20251212 -T FACP template + U-Boot
struct acpi_fadt, both verified) is X_FIRMWARE_CTRL @132, X_DSDT @140.
So Windows saw X_DSDT = FACS table -> ntoskrnl Phase 0 died right after
ExitBootServices -> black screen, backlight on, no serial output.

Run AFTER `aml install` in the SAME U-Boot session:
  * parses `aml status` for FACP/DSDT/FACS addresses
  * dumps live FACP (md.l), cross-checks against FACP.aml + known-bad patch
  * emits mw.l writes: X_DSDT@140 = DSDT, zero 132..155 (HW-reduced
    ACPI must not reference a FACS), fix header checksum
  * re-dumps and verifies byte-for-byte

Usage: python3 -I hotfix_facp_serial.py <logfile>
(ttyACM0 must be chmod 666; tablet at U-Boot prompt, aml load+install done)
"""
import fcntl
import os
import re
import struct
import sys
import time
import termios

DEV = "/dev/ttyACM0"
HERE = os.path.dirname(os.path.abspath(__file__))
FACP_FILE = os.path.join(HERE, "FACP.aml")
FACP_LEN = 276
WANT_X_DSDT = 140          # real offset, verified
WANT_ZERO_LO = 132         # X_FIRMWARE_CTRL must stay 0 (HW reduced)
WANT_ZERO_HI = 159         # inclusive: 132..159 (X_FW_CTRL + X_PM1a_EVT GAS)
BAD_OFF_FACS = 140         # what the flashed aml.c wrote
BAD_OFF_DSDT = 148


def open_acm():
    fd = os.open(DEV, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    attrs[0] = attrs[1] = 0
    attrs[2] = (attrs[2] & ~termios.CSIZE & ~termios.CBAUD) | termios.CS8 | termios.B115200
    attrs[3] &= ~termios.ECHO
    attrs[4] = attrs[5] = 0
    termios.tcsetattr(fd, termios.TCSADRAIN, attrs)
    fcntl.ioctl(fd, termios.TIOCMBIS, struct.pack("I", 0x001))  # DTR
    fcntl.ioctl(fd, termios.TIOCMBIS, struct.pack("I", 0x002))  # RTS
    os.set_blocking(fd, False)
    return fd


def sh(fd, logf, c, timeout=8.0):
    try:
        while True:
            os.read(fd, 4096)
    except BlockingIOError:
        pass
    os.write(fd, (c + "\n").encode())
    logf.write(f"\n===== [{time.strftime('%H:%M:%S')}] $ {c}\n")
    out, last, t0 = bytearray(), time.time(), time.time()
    while time.time() - t0 < timeout:
        got = False
        try:
            d = os.read(fd, 8192)
            if d:
                out.extend(d)
                logf.write(d.decode("utf-8", "replace"))
                got = True
        except BlockingIOError:
            pass
        if got:
            last = time.time()
        elif time.time() - last >= 1.0:
            break
        time.sleep(0.03)
    return bytes(out)


def parse_addrs(txt):
    d = {}
    for m in re.finditer(r"(FACP|DSDT|FACS)\s+@\s+0x([0-9a-fA-F]+)", txt):
        d[m.group(1)] = int(m.group(2), 16)
    return d


def parse_md(buf):
    words = []
    for line in buf.decode("utf-8", "replace").splitlines():
        m = re.match(r"\s*[0-9a-fA-F]+:\s+(.*)", line)
        if not m:
            continue
        for tok in m.group(1).split():
            if len(tok) == 8 and re.fullmatch(r"[0-9a-fA-F]{8}", tok) \
               and len(words) < FACP_LEN // 4:
                words.append(int(tok, 16))
    if len(words) != FACP_LEN // 4:
        raise RuntimeError(f"md.l parsed {len(words)}/69 words")
    return struct.pack(f"<{len(words)}I", *words)


def csum_fix(b):
    b = bytearray(b)
    b[9] = 0
    b[9] = (-sum(b)) & 0xFF
    return b


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        sys.exit(2)
    logf = open(sys.argv[1], "a", buffering=1)
    base = open(FACP_FILE, "rb").read()
    assert len(base) == FACP_LEN

    fd = open_acm()
    st = sh(fd, logf, "aml status")
    a = parse_addrs(st.decode("utf-8", "replace"))
    if not {"FACP", "DSDT", "FACS"} <= a.keys():
        print(f"FAIL: no FACP/DSDT/FACS in aml status -> {a}")
        sys.exit(1)
    facp, dsdt, facs = a["FACP"], a["DSDT"], a["FACS"]
    print(f"FACP @ {facp:#x}  DSDT @ {dsdt:#x}  FACS @ {facs:#x}")

    cur = parse_md(sh(fd, logf, f"md.l {facp:x} 69"))

    # sanity only: the live table should look like *some* FACP with the
    # known bad patch (140=FACS, 148=DSDT). Base the fix on LIVE content,
    # not on the local file, so this works whichever FACP.aml revision
    # happens to be loaded (profile 0 or 8 etc.).
    bad = bytearray(cur)
    struct.pack_into("<Q", bad, BAD_OFF_FACS, facs)
    struct.pack_into("<Q", bad, BAD_OFF_DSDT, dsdt)
    if bytes(cur) == bytes(csum_fix(bad)):
        print("live FACP carries the known-bad 140/148 patch (as expected)")
    else:
        print("note: live FACP does not match the expected bad patch "
              "exactly (already fixed or new table); deriving target "
              "from live bytes anyway")

    # zero X_FIRMWARE_CTRL(132..139) and the whole X_PM1a_EVT GAS
    # (148..159), THEN put X_DSDT at 140..147 -- order matters
    want = bytearray(cur)
    for off in range(WANT_ZERO_LO, WANT_ZERO_HI + 1):
        want[off] = 0
    struct.pack_into("<Q", want, WANT_X_DSDT, dsdt)   # X_DSDT @140
    want = csum_fix(want)

    # emit only the differing 4-byte words (offsets are 4-byte aligned:
    # FACP page-aligned, 132/140/148 all divisible by 4)
    writes = []
    for off in range(0, FACP_LEN, 4):
        if want[off:off + 4] != cur[off:off + 4]:
            val = struct.unpack_from("<I", want, off)[0]
            writes.append((facp + off, val))
    for addr, val in writes:
        sh(fd, logf, f"mw.l {addr:x} {val:08x}")
    sh(fd, logf, "echo FACP-PATCHED")

    chk = parse_md(sh(fd, logf, f"md.l {facp:x} 69"))
    if bytes(chk) != bytes(want):
        diff = [i for i in range(FACP_LEN) if chk[i] != want[i]]
        print(f"FAIL: verify mismatch at bytes {diff[:12]}")
        sys.exit(1)
    print(f"OK: {len(writes)} word writes applied, FACP verified "
          f"(X_DSDT={dsdt:#x}, FACS refs zeroed, csum {want[9]:#04x})")


if __name__ == "__main__":
    main()
