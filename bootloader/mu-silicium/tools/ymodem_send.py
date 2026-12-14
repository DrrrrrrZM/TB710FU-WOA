#!/usr/bin/env python3
"""Minimal YMODEM sender: push a file to U-Boot `loady` over /dev/ttyACM0.
Usage: python3 ymodem_send.py <file> <load_addr>
"""
import os, sys, time, termios

PORT = '/dev/ttyACM0'
SOH, STX, EOT, ACK, NAK, CAN, CRC_CH = 0x01, 0x02, 0x04, 0x06, 0x15, 0x18, 0x43

def crc16(data: bytes) -> int:
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc

class Port:
    def __init__(self):
        self.fd = os.open(PORT, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        a = termios.tcgetattr(self.fd)
        a[0] = 0; a[1] = 0; a[3] = 0
        a[4] = a[5] = 115200
        termios.tcsetattr(self.fd, termios.TCSANOW, a)
    def drain(self):
        try:
            while True: os.read(self.fd, 65536)
        except BlockingIOError: pass
    def write(self, b: bytes):
        while b:
            n = os.write(self.fd, b[:512])
            b = b[n:]
    def read(self, timeout=1.0):
        buf = b''; t0 = time.time()
        while time.time() - t0 < timeout:
            try:
                d = os.read(self.fd, 4096)
                if d: buf += d
            except BlockingIOError: pass
            time.sleep(0.01)
        return buf

def send_block(p, seq, data):
    # data is 128 or 1024 bytes
    marker = SOH if len(data) == 128 else STX
    body = bytes([seq & 0xFF, (~seq) & 0xFF]) + data
    pkt = bytes([marker]) + body + crc16(data).to_bytes(2, 'big')
    for attempt in range(10):
        p.write(pkt)
        for _ in range(20):
            r = p.read(0.5)
            if ACK in r: return True
            if NAK in r: break          # resend
            if CAN in r: raise RuntimeError('receiver CAN')
        else:
            continue
    return False

def main():
    path, addr = sys.argv[1], sys.argv[2]
    data = open(path, 'rb').read()
    name = os.path.basename(path).encode()
    p = Port()
    p.drain()

    # kick off loady
    p.write(f'loady {addr}\r\n'.encode())
    print(f'loady {addr} sent, waiting for receiver CRC ...', flush=True)

    t0 = time.time()
    while time.time() - t0 < 30:
        if CRC_CH in p.read(0.5): break
    else:
        raise RuntimeError('no CRC handshake from U-Boot')

    # block 0: filename + size
    hdr = name + b'\x00' + str(len(data)).encode() + b'\x00'
    blk0 = hdr[:128].ljust(128, b'\x00')
    if not send_block(p, 0, blk0):
        raise RuntimeError('block0 failed')
    # after block0 receiver sends ACK + 'C'
    t0 = time.time()
    while time.time() - t0 < 10:
        if CRC_CH in p.read(0.5): break
    print('block0 acked', flush=True)

    seq = 1
    off = 0
    B = 1024
    while off < len(data):
        chunk = data[off:off + B]
        chunk = chunk.ljust(B, b'\x1A')  # pad with ^Z
        t0 = time.time()
        if not send_block(p, seq, chunk):
            raise RuntimeError(f'data block {seq} failed')
        off += B; seq = (seq + 1) & 0xFF
        if seq % 64 == 1:
            print(f'  {off}/{len(data)} ({off * 100 // len(data)}%)', flush=True)

    # EOT: receiver NAKs first, ACKs second
    for attempt in range(5):
        p.write(bytes([EOT]))
        r = p.read(1.0)
        if ACK in r: break
    print('EOT acked', flush=True)

    # final null block
    t0 = time.time()
    while time.time() - t0 < 10:
        if CRC_CH in p.read(0.5): break
    send_block(p, 0, b'\x00' * 128)
    print('transfer complete', flush=True)

if __name__ == '__main__':
    main()
