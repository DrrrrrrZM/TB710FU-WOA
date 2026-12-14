#!/usr/bin/env python3
"""Pack TB710FU Mu-Silicium pure-UEFI (BootShim + FD) into an Android Boot
Header v4 image signed with TB710FU's AVB testkey_rsa4096.pem.
"""
import argparse
import hashlib
import os
import re
import struct
import subprocess
import sys

PAGE = 4096
PART_SIZE = 100663296
TOOLS = "/run/media/asus/Work/PadProGT/distro-arch/tb710fu-archlinux/build/tools"
AVBTOOL = os.path.join(TOOLS, "avbtool.py")
TESTKEY = os.path.join(TOOLS, "testkey_rsa4096.pem")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument(
        "--base",
        default="/run/media/asus/Work/PadProGT/work/bootrepack-20261122/boot_kshim_sdi_fix.img",
        help="Reference v4 boot image for header template and AVB metadata",
    )
    ap.add_argument(
        "--uefi",
        default="/run/media/asus/Work/PadProGT/work/woa-mu/mu-p1-tb710fu-dbg110-lpi-fix.bin",
        help="Path to Mu-Silicium BootShim+FD binary",
    )
    ap.add_argument("--out", required=True, help="Output signed boot_a.img path")
    a = ap.parse_args()

    uefi = open(a.uefi, "rb").read()
    assert uefi[0x38:0x3C] == b"ARMd", "UEFI payload missing ARM64 Image magic 'ARMd'"
    text_off, img_sz = struct.unpack_from("<QQ", uefi, 0x08)
    # BootShim header stores FD_SIZE (0x400000) in image_size while total payload is FD_SIZE + shim (~0x70)
    assert 0x100000 <= img_sz < 64 * 1024 * 1024, f"invalid ARM64 image_size {img_sz:#x}"
    assert len(uefi) <= img_sz + 0x10000, f"unexpected payload size {len(uefi):#x} vs image_size {img_sz:#x}"

    base = open(a.base, "rb").read()
    assert len(base) == PART_SIZE, f"base size {len(base)} != {PART_SIZE}"
    assert base[:8] == b"ANDROID!", "base is not an ANDROID! boot image"
    hdr_ver = struct.unpack_from("<I", base, 40)[0]
    assert hdr_ver == 4, f"expected header v4, got {hdr_ver}"

    hdr = bytearray(base[:PAGE])
    struct.pack_into("<I", hdr, 8, len(uefi))
    struct.pack_into("<I", hdr, 12, 0)
    hdr[44 : 44 + 1536] = b"\0" * 1536

    payload_cap = PART_SIZE - 1024 * 1024
    raw = bytes(hdr) + uefi
    assert len(raw) <= payload_cap
    raw += b"\0" * (payload_cap - len(raw))

    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, "wb") as f:
        f.write(raw)

    info = subprocess.run(
        [sys.executable, AVBTOOL, "info_image", "--image", a.base],
        capture_output=True,
        text=True,
        check=True,
    ).stdout
    salt = info.split("Salt:")[1].split("\n")[0].strip()
    rb = info.split("Rollback Index:")[1].split("\n")[0].strip()
    props, seen = [], set()
    for k, v in re.findall(r"Prop: (\S+) -> '([^']*)'", info):
        if (k, v) not in seen:
            seen.add((k, v))
            props += ["--prop", f"{k}:{v}"]

    subprocess.run(
        [
            sys.executable,
            AVBTOOL,
            "add_hash_footer",
            "--image",
            a.out,
            "--partition_name",
            "boot",
            "--partition_size",
            str(PART_SIZE),
            "--key",
            TESTKEY,
            "--algorithm",
            "SHA256_RSA4096",
            "--rollback_index",
            rb,
            "--salt",
            salt,
        ]
        + props,
        check=True,
    )

    sys.path.insert(0, os.path.dirname(TOOLS))
    from make_vbmeta import verify_chain_image

    pk = a.out + ".pub"
    subprocess.run(
        [sys.executable, AVBTOOL, "extract_public_key", "--key", TESTKEY, "--output", pk],
        check=True,
    )
    try:
        verify_chain_image(a.out, open(pk, "rb").read(), "boot")
    finally:
        if os.path.exists(pk):
            os.remove(pk)

    final_bytes = open(a.out, "rb").read()
    assert len(final_bytes) == PART_SIZE
    sha = hashlib.sha256(final_bytes).hexdigest()
    with open(a.out + ".sha256", "w") as f:
        f.write(f"{sha}  {os.path.basename(a.out)}\n")
    print(f"OK: {a.out}")
    print(f"    uefi.bin  : {len(uefi)} bytes (text_offset={text_off:#x}, image_size={img_sz:#x})")
    print(f"    boot_a.img: {len(final_bytes)} bytes (v4, AVB SHA256_RSA4096 verified)")
    print(f"    sha256    : {sha}")


if __name__ == "__main__":
    main()
