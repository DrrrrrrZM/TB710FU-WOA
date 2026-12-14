#!/usr/bin/env python3
"""Send one command to the tablet U-Boot shell over /dev/ttyACM0 and print the reply.
Usage: python3 uboot_cmd.py "command" [timeout_seconds]
"""
import os, sys, time, termios

PORT = os.environ.get('UBOOT_PORT', '/dev/ttyACM0')

def run(cmd: str, timeout: float = 6.0) -> str:
    fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    attrs = termios.tcgetattr(fd)
    attrs[0] = 0; attrs[1] = 0; attrs[3] = 0
    attrs[4] = attrs[5] = 115200
    termios.tcsetattr(fd, termios.TCSANOW, attrs)
    # drain pending input
    try:
        while True:
            os.read(fd, 65536)
    except BlockingIOError:
        pass
    os.write(fd, cmd.encode() + b'\r\n')
    buf = b''
    t0 = time.time()
    idle = 0.0
    while time.time() - t0 < timeout:
        try:
            d = os.read(fd, 65536)
            if d:
                buf += d
                idle = 0.0
            else:
                idle += 0.05
        except BlockingIOError:
            idle += 0.05
        time.sleep(0.02)
        # stop after 0.8s of silence (prompt reached) and we saw a '=> '
        if buf and idle >= 0.8:
            break
    os.close(fd)
    return buf.decode('utf-8', 'replace')

if __name__ == '__main__':
    cmd = sys.argv[1]
    tmo = float(sys.argv[2]) if len(sys.argv) > 2 else 6.0
    print(run(cmd, tmo))
