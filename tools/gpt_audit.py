"""Cross-LUN GPT audit for tb710fu (UFS, 4 KiB logical sectors).  READ-ONLY.

Input files must be raw dumps of the leading blocks of each LUN, captured with
the media's own sector size, e.g. on the tablet:

    dd if=/dev/sda bs=4096 count=34 of=/root/gpt-p0/sda.gpt

On 4 KiB media the GPT primary header lives in LBA1 (byte offset 4096), not
LBA0 -- which is why the older 512-byte-oriented gpt_dump.py mis-reads these.

Reports, per LUN: the DiskGUID and every partition entry; then across ALL LUNs:
any duplicate partition unique GUID.

Why this matters: on rm9 (RedMagic 9 Pro, same SM8650/Lanai family) Windows'
storufs driver rewrote the GPT header on all six UFS LUNs because the phone's
LUNs shared partition unique GUIDs. That collision has to be ruled out before
any Windows boot. See reports/woa-feasibility-tb710fu-20261127.md section 6.

Usage: python3 gpt_audit.py FILE [FILE ...]
Exit status: 0 = no collision, 1 = collision found, 2 = usage error.
"""
from __future__ import annotations

import struct
import sys

SECTOR = 4096  # tb710fu UFS LUNs report LOG-SEC 4096 (lsblk -o LOG-SEC confirms)

# GPT header field offsets (UEFI 2.x, section 5.3.2) -- explicit, not a
# single format string, so a slipped field cannot silently cascade.
H_SIG, H_REV, H_SZ, H_CRC, H_RES = 0, 8, 12, 16, 20
H_MY_LBA, H_ALT_LBA = 24, 32
H_FIRST_USABLE, H_LAST_USABLE = 40, 48
H_DISK_GUID = 56
H_ENTRIES_LBA, H_NUM_ENTRIES, H_ENTRY_SIZE, H_ENTRIES_CRC = 72, 80, 84, 88

# Partition entry field offsets
E_TYPE_GUID, E_UID_GUID = 0, 16
E_FIRST_LBA, E_LAST_LBA, E_ATTRS = 32, 40, 48
E_NAME = 56  # 72 bytes, UTF-16LE


def guid_str(raw: bytes) -> str:
    """Mixed-endian GPT GUID -> canonical string (first three fields LE)."""
    d1, d2, d3 = struct.unpack_from("<IHH", raw, 0)
    return (f"{d1:08X}-{d2:04X}-{d3:04X}-"
            f"{raw[8:10].hex()}-{raw[10:16].hex()}").upper()


def u32(data: bytes, off: int) -> int:
    return struct.unpack_from("<I", data, off)[0]


def u64(data: bytes, off: int) -> int:
    return struct.unpack_from("<Q", data, off)[0]


def parse(data: bytes, label: str) -> dict | None:
    """Decode one LUN's GPT. Returns None when no header is present."""
    if data[SECTOR : SECTOR + 8] == b"EFI PART":
        hdr_off, hdr_lba = SECTOR, 1        # 4 KiB media: primary header at LBA1
    elif data[:8] == b"EFI PART":
        hdr_off, hdr_lba = 0, 0             # 512 B media dumped at LBA0
    else:
        print(f"{label}: no GPT header (LBA0 magic={data[:8]!r}, "
              f"LBA1 magic={data[SECTOR:SECTOR + 8]!r})")
        return None

    my_lba = u64(data, hdr_off + H_MY_LBA)
    entries_lba = u64(data, hdr_off + H_ENTRIES_LBA)
    num_entries = u32(data, hdr_off + H_NUM_ENTRIES)
    entry_size = u32(data, hdr_off + H_ENTRY_SIZE)

    if not (16 <= entry_size <= 4096 and 0 < num_entries <= 4096):
        print(f"{label}: implausible header "
              f"(num_entries={num_entries} entry_size={entry_size})")
        return None

    # entries_lba is an absolute LBA on the media; the dump starts at LBA0, so
    # the array begins at entries_lba * SECTOR -- equivalently hdr_off plus the
    # LBA distance from the header.
    arr_off = hdr_off + (entries_lba - my_lba) * SECTOR

    parts = []
    for i in range(num_entries):
        base = arr_off + i * entry_size
        if base + entry_size > len(data):
            break
        e = data[base : base + entry_size]
        if e[:16] == b"\x00" * 16:
            continue
        parts.append(dict(
            idx=i + 1,
            ptype=guid_str(e[E_TYPE_GUID : E_TYPE_GUID + 16]),
            puid=guid_str(e[E_UID_GUID : E_UID_GUID + 16]),
            first_lba=u64(e, E_FIRST_LBA),
            last_lba=u64(e, E_LAST_LBA),
            name=e[E_NAME : E_NAME + 72].split(b"\x00\x00")[0]
                  .decode("utf-16-le", "replace"),
        ))

    return dict(
        label=label,
        my_lba=my_lba,
        alt_lba=u64(data, hdr_off + H_ALT_LBA),
        last_lba=u64(data, hdr_off + H_LAST_USABLE),
        disk_guid=guid_str(data[hdr_off + H_DISK_GUID : hdr_off + H_DISK_GUID + 16]),
        entries_lba=entries_lba,
        num_entries=num_entries,
        entry_size=entry_size,
        parts=parts,
    )


def main(argv: list[str]) -> int:
    if not argv:
        print(__doc__)
        return 2

    tables = []
    for path in argv:
        with open(path, "rb") as fh:
            t = parse(fh.read(), path.rsplit("/", 1)[-1])
        if t:
            tables.append(t)

    seen: dict[str, list[tuple[str, str]]] = {}
    total = 0
    for t in tables:
        print(f"{t['label']:14s} DiskGUID={t['disk_guid']}  "
              f"parts={len(t['parts']):3d}/{t['num_entries']:3d}  "
              f"esz={t['entry_size']}  entries_lba={t['entries_lba']}")
        total += len(t['parts'])
        for p in t['parts']:
            seen.setdefault(p["puid"], []).append((t["label"], p["name"]))

    dups = {k: v for k, v in seen.items() if len(v) > 1}
    dg = [t["disk_guid"] for t in tables]
    print(f"\nLUNs audited          : {len(tables)}")
    print(f"total partitions      : {total}")
    print(f"distinct unique GUIDs : {len(seen)}")
    print(f"DUPLICATE unique GUIDs: {len(dups)}")
    for k, v in sorted(dups.items()):
        print(f"  DUP {k}  {v}")
    print(f"DiskGUIDs all distinct: {len(set(dg)) == len(dg)}")

    if dups:
        print("\nVERDICT: COLLISION PRESENT -- fix GUIDs before any Windows boot.")
        return 1
    print("\nVERDICT: no partition-unique-GUID collision across LUNs -> rm9's "
          "storufs GPT-rewrite trigger condition is NOT present on tb710fu.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
