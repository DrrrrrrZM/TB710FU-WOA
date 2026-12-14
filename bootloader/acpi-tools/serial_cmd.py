#!/usr/bin/env python3
"""Send read-only U-Boot shell commands over USB ACM and capture output.

Usage: python3 -I serial_cmd.py <output_dir> "cmd1" "cmd2" ...
Each command's raw output is saved to <output_dir>/<n>_<slug>.txt.
"""
import fcntl
import os
import re
import struct
import sys
import time
import termios

DEV = "/dev/ttyACM0"
BAUD = 115200
PROMPT = b"=> "


def drain(fd, buf):
    try:
        while True:
            data = os.read(fd, 4096)
            if not data:
                break
            buf.extend(data)
    except BlockingIOError:
        pass


def run_cmd(fd, cmd, timeout=15.0, quiet=0.9):
    os.set_blocking(fd, False)
    buf = bytearray()
    drain(fd, buf)  # flush stale output
    os.write(fd, (cmd + "\n").encode())
    deadline = time.time() + timeout
    out = bytearray()
    last_data = time.time()
    while time.time() < deadline:
        got = False
        try:
            data = os.read(fd, 8192)
            if data:
                out.extend(data)
                got = True
        except BlockingIOError:
            pass
        if got:
            last_data = time.time()
            continue
        # quiet period elapsed AND output ends at a fresh prompt -> done
        settled = time.time() - last_data >= quiet
        if settled and out.rstrip().endswith(b"=>"):
            # make sure this isn't just the echo of our own command
            tail = out.rstrip()
            if not tail.endswith(cmd.encode()) and b"=> " in tail[-4:]:
                break
        time.sleep(0.05)
    os.set_blocking(fd, True)
    return out.decode("utf-8", "replace")


def main():
    outdir = sys.argv[1]
    cmds = sys.argv[2:]
    os.makedirs(outdir, exist_ok=True)
    fd = os.open(DEV, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    attrs[0] = attrs[1] = 0  # iflag, oflag raw
    attrs[2] = (attrs[2] & ~termios.CSIZE & ~termios.CBAUD) | termios.CS8 | termios.B115200
    attrs[3] = attrs[3] & ~termios.ECHO
    attrs[4] = attrs[5] = 0  # vmin=0, vtime=0
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    # U-Boot ACM gadget only transmits when DTR/RTS are asserted
    fcntl.ioctl(fd, termios.TIOCMBIS, struct.pack("I", 0x001))  # DTR
    fcntl.ioctl(fd, termios.TIOCMBIS, struct.pack("I", 0x002))  # RTS
    try:
        for i, cmd in enumerate(cmds, 1):
            out = run_cmd(fd, cmd)
            slug = re.sub(r"[^A-Za-z0-9._-]+", "_", cmd)[:60]
            path = os.path.join(outdir, f"{i:02d}_{slug}.txt")
            with open(path, "w") as f:
                f.write(f"$ {cmd}\n{out}")
            print(f"=== [{i}] {cmd} -> {path} ({len(out)} bytes)")
            # echo first 3 lines for quick eyeball
            for line in out.splitlines()[:6]:
                print("   ", line)
    finally:
        termios.tcsetattr(fd, termios.TCSADRAIN, attrs)
        os.close(fd)


if __name__ == "__main__":
    main()
