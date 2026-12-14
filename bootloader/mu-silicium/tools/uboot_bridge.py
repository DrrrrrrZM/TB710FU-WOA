#!/usr/bin/env python3
"""Expose the tablet's U-Boot USB serial console (ttyACM0) on 127.0.0.1:5555.

Run on the host (as user asus; membership in uucp is enough, no sudo needed):

    python3 /run/media/asus/Work/PadProGT/work/woa-mu/tools/uboot_bridge.py

Then the agent can connect to 127.0.0.1:5555 and drive the U-Boot shell.
All traffic is mirrored to /run/media/asus/Work/PadProGT/work/woa-mu/tools/uboot-serial.log
"""

import os
import select
import socket
import sys
import termios
import time
import tty

SERIAL = os.environ.get("UBOOT_SERIAL", "/dev/ttyACM0")
HOST = "127.0.0.1"
PORT = int(os.environ.get("UBOOT_BRIDGE_PORT", "5555"))
BAUD = int(os.environ.get("UBOOT_BAUD", "115200"))
LOG = os.environ.get(
    "UBOOT_BRIDGE_LOG",
    "/run/media/asus/Work/PadProGT/work/woa-mu/tools/uboot-serial.log",
)


def set_baud(fd, baud):
    attrs = termios.tcgetattr(fd)
    # try the platform constant, else B115200
    const = getattr(termios, "B%d" % baud, termios.B115200)
    attrs[4] = const
    attrs[5] = const
    attrs[3] = (attrs[3] | termios.CLOCAL | termios.CREAD) & ~termios.ICANON
    attrs[6][termios.VMIN] = 0
    attrs[6][termios.VTIME] = 10  # 1 ms
    termios.tcsetattr(fd, termios.TCSANOW, attrs)


def log_line(tag, data):
    stamp = time.strftime("%Y-%m-%d %H:%M:%S")
    with open(LOG, "ab", buffering=0) as f:
        for line in data.splitlines(keepends=True):
            f.write(("%s %s " % (stamp, tag)).encode() + line)


def main():
    try:
        sfd = os.open(SERIAL, os.O_RDWR | os.O_NOCTTY)
    except OSError as e:
        print("Cannot open %s: %s" % (SERIAL, e), file=sys.stderr)
        return 1

    tty.setraw(sfd)
    set_baud(sfd, BAUD)
    termios.tcflush(sfd, termios.TCIOFLUSH)

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind((HOST, PORT))
    srv.listen(1)
    print("Bridge ready: %s <-> tcp://%s:%d (log: %s)" % (SERIAL, HOST, PORT, LOG), flush=True)

    client = None
    try:
        while True:
            rl, _, _ = select.select([srv, sfd] + ([client] if client else []), [], [], 0.5)
            for r in rl:
                if r is srv:
                    new, addr = srv.accept()
                    if client:
                        new.close()
                        continue
                    client = new
                    print("Client connected: %s" % (addr,), flush=True)
                    continue
                if r is sfd:
                    data = os.read(sfd, 4096)
                    if data and client:
                        try:
                            client.sendall(data)
                        except OSError:
                            pass
                    if data:
                        log_line("UBOOT", data)
                    continue
                if r is client:
                    data = client.recv(4096)
                    if not data:
                        print("Client disconnected", flush=True)
                        client.close()
                        client = None
                        continue
                    os.write(sfd, data)
                    log_line("AGENT", data)
    except KeyboardInterrupt:
        pass
    finally:
        if client:
            client.close()
        srv.close()
        os.close(sfd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
