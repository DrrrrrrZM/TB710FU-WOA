#!/usr/bin/env python3
"""acf2regs.py - parse an Awinic ACF file (aw88395 container) into aw88461_acf_regs.h.

Nothing here is hand-transcribed: every register value in the generated header is copied
byte-for-byte out of the ACF, and the parse is validated against the container layout that
the vendor parser uses (sound/soc/codecs/aw88395/{aw88395_data_type.h,aw88395_lib.h}):

  aw_cfg_hdr (0x50 bytes)
    +0x00 u32  id            0x0a15f908
    +0x04 char project[24]   "P805"
    +0x1C char custom[16]    "awinic"
    +0x2C char version[4]
    +0x30 u32  author_id
    +0x34 u32  ddt_size      total size of the aw_cfg_dde array (ddt_num * stride)
    +0x38 u32  ddt_num       number of aw_cfg_dde entries
    +0x3C u32  hdr_offset    file offset of the aw_cfg_dde array
    +0x40 u32  hdr_version   1
    +0x44 u32  reserved[3]

  aw_cfg_dde (ddt_size bytes, ddt_num of them at hdr_offset)
    +0x00 u32  type         2 = AW88395_DEV_DEFAULT_TYPE_ID
    +0x04 char dev_name[16]  "aw88461"
    +0x14 u16  dev_index    audio channel (0..3 = TDM slot)
    +0x16 u16  dev_bus      0xffff (wildcard)
    +0x18 u16  dev_addr     0xffff (wildcard)
    +0x1A u16  dev_profile  0 = AW88395_PROFILE_MUSIC, 10 = monitor variant
    +0x1C u32  data_type    4 = ACF_SEC_TYPE_HDR_REG
    +0x20 u32  data_size    size of the register-bin section
    +0x24 u32  data_offset  file offset of the register-bin section
    +0x28 u32  data_crc
    +0x2C u32  reserved[5]

  register-bin section (aw88395_lib.h HEADER_LEN=60, VALID_DATA_ADDR_OFFSET=60)
    +0x00 u32  check_sum     sum of every byte from +0x04 for (header_len + bin_data_len)
    +0x04 u32  header_ver    0x01000000
    +0x08 u32  bin_data_type 0 = DATA_TYPE_REGISTER
    +0x0C u32  bin_data_ver  1 = DATA_VERSION_V1
    +0x10 u32  bin_data_len  = len of the {reg,val} payload
    +0x18 char chip_type[8]  "AW88461"
    +0x3C u32  reg_num       number of {u16 reg, u16 val} pairs, terminator included
    +0x40       reg_num pairs, the last of which is the {0xff00, 0} terminator

Only the dev_profile==0 (music) sections are emitted: 4 of them, one per audio channel.
They differ in three interface registers (0x06/0x07/0x08) which carry the TDM slot and
the serial-data-line select, so the second array generated here is that per-slot overlay.
"""
import struct
import sys

ACF_MAGIC = 0x0A15F908
HDR_SIZE = 0x50
CFG_HDR_VERSION = 1
DDE_DEFAULT_TYPE = 2          # AW88395_DEV_DEFAULT_TYPE_ID
PROFILE_MUSIC = 0             # AW88395_PROFILE_MUSIC
SEC_TYPE_HDR_REG = 4          # ACF_SEC_TYPE_HDR_REG
BIN_HEADER_LEN = 60           # aw88395_lib.h HEADER_LEN / VALID_DATA_ADDR_OFFSET
BIN_HEADER_VERSION = 0x01000000
BIN_DATA_TYPE_REGISTER = 0
BIN_DATA_VERSION_V1 = 1
REG_END = 0xFF                # (0xff00, 0x0000) terminates a register table

# aw88461.c aw88461_load_profile() rejects any register outside these ranges.
REG_ALLOWED = [(3, 0x1F), (0x30, 0x38), (0x3A, 0x3F), (0x50, 0x6D)]
# Registers the ACF carries but aw88461.c overrides at write time (power/volume state).
REG_SPECIAL = {0x03: "SYSINTM", 0x04: "SYSCTRL", 0x05: "SYSCTRL2"}


def u32(buf, off):
    return struct.unpack_from("<I", buf, off)[0]


def u16(buf, off):
    return struct.unpack_from("<H", buf, off)[0]


def cstr(raw):
    return raw.split(b"\0", 1)[0].decode("ascii", "replace")


def parse_section(buf, dde):
    """Return the (reg, val) pairs of one ACF_SEC_TYPE_HDR_REG section."""
    off, size = dde["data_offset"], dde["data_size"]
    if off + size > len(buf) or size <= BIN_HEADER_LEN:
        raise SystemExit(f"section out of range (off=0x{off:x} size=0x{size:x})")

    check_sum = u32(buf, off)
    header_ver = u32(buf, off + 4)
    data_type = u32(buf, off + 8)
    data_ver = u32(buf, off + 12)
    data_len = u32(buf, off + 16)
    chip = cstr(buf[off + 0x18:off + 0x20])
    if header_ver != BIN_HEADER_VERSION:
        raise SystemExit(f"bad bin header version 0x{header_ver:08x} at 0x{off:x}")
    if data_type != BIN_DATA_TYPE_REGISTER or data_ver != BIN_DATA_VERSION_V1:
        raise SystemExit(f"unexpected section type {data_type}/{data_ver} at 0x{off:x}")
    total = BIN_HEADER_LEN + data_len
    if total > size:
        raise SystemExit(f"section payload overruns dde size at 0x{off:x}")
    actual = sum(buf[off + 4:off + total]) & 0xFFFFFFFF
    if actual != check_sum:
        raise SystemExit(f"checksum mismatch at 0x{off:x}: 0x{check_sum:08x} != 0x{actual:08x}")

    count = u32(buf, off + BIN_HEADER_LEN)
    raw = [(u16(buf, off + BIN_HEADER_LEN + 4 + i * 4),
            u16(buf, off + BIN_HEADER_LEN + 6 + i * 4)) for i in range(count)]
    if 4 + count * 4 != data_len:
        raise SystemExit(f"bin_data_len {data_len} != count {count} payload size")
    if raw[-1][0] != REG_END:
        raise SystemExit(f"last counted pair is not the 0xff00 terminator: {raw[-1]}")
    pairs = raw[:-1]
    for reg, _ in pairs:
        if not any(lo <= reg <= hi for lo, hi in REG_ALLOWED):
            raise SystemExit(f"register 0x{reg:02x} outside the aw88461 whitelist")
    return pairs, chip, check_sum


def main(argv):
    src = argv[1] if len(argv) > 1 else "aw882xx_acf.bin"
    dst = argv[2] if len(argv) > 2 else "aw88461_acf_regs.h"
    buf = open(src, "rb").read()

    if len(buf) < HDR_SIZE or u32(buf, 0) != ACF_MAGIC:
        raise SystemExit("not an ACF container (bad id)")
    project = cstr(buf[0x04:0x1C])
    vendor = cstr(buf[0x1C:0x2C])
    ddt_size, ddt_num, hdr_offset, hdr_version = (u32(buf, 0x34), u32(buf, 0x38),
                                                  u32(buf, 0x3C), u32(buf, 0x40))
    if hdr_version != CFG_HDR_VERSION:
        raise SystemExit(f"unsupported ACF header version {hdr_version}")
    if ddt_size % ddt_num:
        raise SystemExit("ddt_size is not a multiple of ddt_num")
    stride = ddt_size // ddt_num
    if hdr_offset + ddt_size > len(buf):
        raise SystemExit("DDE array runs past the end of the file")

    print(f"ACF {src}: project={project} vendor={vendor} size={len(buf)}")
    print(f"  ddt_size=0x{ddt_size:x} ddt_num={ddt_num} stride=0x{stride:x} "
          f"hdr_offset=0x{hdr_offset:x} ver={hdr_version}")

    music = {}          # dev_index -> (pairs, chip, checksum, data_offset)
    for i in range(ddt_num):
        o = hdr_offset + i * stride
        dde = {
            "type": u32(buf, o + 0x00),
            "name": cstr(buf[o + 0x04:o + 0x14]),
            "dev_index": u16(buf, o + 0x14),
            "dev_bus": u16(buf, o + 0x16),
            "dev_addr": u16(buf, o + 0x18),
            "dev_profile": u16(buf, o + 0x1A),
            "data_type": u32(buf, o + 0x1C),
            "data_size": u32(buf, o + 0x20),
            "data_offset": u32(buf, o + 0x24),
            "data_crc": u32(buf, o + 0x28),
        }
        print(f"  dde{i}: name={dde['name']} ch={dde['dev_index']} profile={dde['dev_profile']} "
              f"type={dde['type']} data_type={dde['data_type']} "
              f"off=0x{dde['data_offset']:x} size=0x{dde['data_size']:x}")
        if dde["type"] != DDE_DEFAULT_TYPE or dde["data_type"] != SEC_TYPE_HDR_REG:
            continue
        if dde["dev_profile"] != PROFILE_MUSIC:
            continue
        pairs, chip, csum = parse_section(buf, dde)
        if dde["dev_index"] in music:
            raise SystemExit(f"duplicate music profile for channel {dde['dev_index']}")
        music[dde["dev_index"]] = (pairs, chip, csum, dde["data_offset"])
        print(f"    -> music profile ch{dde['dev_index']}: {len(pairs)} pairs, chip={chip}, "
              f"checksum=0x{csum:08x}")

    channels = sorted(music)
    if channels != [0, 1, 2, 3]:
        raise SystemExit(f"expected music profiles for channels 0..3, got {channels}")
    base = music[0][0]
    if any(len(music[c][0]) != len(base) for c in channels):
        raise SystemExit("channel profiles have different register counts")

    # Per-slot overlay: every register whose value differs between channel profiles.
    slot_idx = sorted({i for c in channels for i, (a, b) in enumerate(zip(base, music[c][0]))
                       if a != b})
    if not slot_idx:
        raise SystemExit("channel profiles are identical - no TDM slot data in this ACF")
    slot_regs = [base[i][0] for i in slot_idx]
    print(f"  per-slot overlay regs: {['0x%02x' % r for r in slot_regs]}")

    with open(dst, "w") as f:
        w = f.write
        w("/* Generated by tools/acf2regs.py from aw882xx_acf.bin - do not edit.\n")
        w(f" * ACF: project {project}, vendor {vendor}, chip {music[0][1]}, {ddt_num} profiles.\n")
        w(f" * Music profile (AW88395_PROFILE_MUSIC) of audio channel 0..3: {len(base)} pairs each,\n")
        w(f" * sections at {', '.join('0x%x' % music[c][3] for c in channels)}.\n")
        w(f" * Registers 0x{', 0x'.join('%02x' % r for r in slot_regs)} carry the TDM slot / data-line\n")
        w(" * selection; they are the only values that differ between the four channel profiles.\n */\n")
        w("#pragma once\n\n")
        w("/* aligned(4) so the compiler may fold each {reg,val} pair into one 32-bit load */\n")
        w("typedef struct { unsigned short Reg; unsigned short Val; } AW88461_REG_PAIR;\n\n")
        w("/* ACF music profile, TDM slot 0. 0x03/0x04/0x05 are rewritten by the driver. */\n")
        w("static const AW88461_REG_PAIR g_Aw88461AcfMusic[] __attribute__((aligned(4))) = {\n")
        for reg, val in base:
            note = f" /* {REG_SPECIAL[reg]} */" if reg in REG_SPECIAL else ""
            w(f"    {{ 0x{reg:02X}, 0x{val:04X} }},{note}\n")
        w("};\n\n")
        w("/* Per-TDM-slot overlay: {reg, val} for the audio channel (= TDM slot) in the row. */\n")
        w("#define AW88461_TDM_SLOT_REGS %dU\n" % len(slot_regs))
        w("static const AW88461_REG_PAIR g_Aw88461TdmSlot[4][AW88461_TDM_SLOT_REGS]\n"
          "    __attribute__((aligned(4))) = {\n")
        for c in channels:
            row = [music[c][0][i] for i in slot_idx]
            vals = " ".join("{ 0x%02X, 0x%04X }," % (reg, val) for reg, val in row)
            w(f"    {{ {vals} }},   /* channel {c} */\n")
        w("};\n")
    print(f"wrote {dst}")


if __name__ == "__main__":
    main(sys.argv)
