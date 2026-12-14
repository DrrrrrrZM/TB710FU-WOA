#!/usr/bin/env python3
"""TB710FU P1 minimal ACPI table generator (WoA WinPE stage).

Emits FACP.aml, APIC.aml, GTDT.aml, DSDT.aml, FACS.aml for the 6-core
(cut-down SM8650) tablet. All numbers are sourced from the live DTB /
U-Boot control FDT, verified 2026-11-28:

  - online CPUs: MPIDR 0x0, 0x300..0x700 (0x100/0x200 physically fused)
  - GICD  0x17100000 (64 KiB)
  - GICR  0x17180000, redistributor-stride 0x40000 (DTB property), 8 slots
    (physical slots 1/2 belong to the fused cores 0x100/0x200; the online
    cores are ASSUMED to occupy slots 0,3,4,5,6,7 -- never hard-coded:
    GICC.GICRBaseAddress is 0 and the GICR discovery structure covers the
    full 0x200000 span, so Windows binds each PE by GICR_TYPER.ProcNum,
    which is self-correcting if the slot assumption is wrong)
  - arch timer PPIs 13/14/11/10 -> GSIV 29/30/27/26 (PPI + 16)
  - GSIV(SPI) = DTB SPI cell + 32 (ARM GIC binding; giulia DSDT used the
    raw cell values for TLMM/UART which is WRONG under this formula --
    see REPORT.md)
"""
import struct

OEM_ID = b"TB710FU"
OEM_TBL = b"TB710FUP1"
CREATOR = b"ALMA"

# ---- board constants (from live DTB / control FDT, see REPORT.md) ----
GICD_BASE = 0x17100000
GICR_BASE = 0x17180000
GICR_STRIDE = 0x40000
GICR_SLOTS = 8
GICR_TOTAL = GICR_STRIDE * GICR_SLOTS  # 0x200000, full discovery span
MPIDRS = [0x000, 0x300, 0x400, 0x500, 0x600, 0x700]  # 6 online cores
GSIV_SEC_EL1, GSIV_EL1, GSIV_VIRT, GSIV_EL2 = 29, 30, 27, 26
GTDT_FLAG = 0x06  # bit0 level(0), bit1 active-low(1), bit2 always-on

FADT_FLAG_HW_REDUCED_ACPI = 1 << 20
FADT_FLAG_LOW_POWER_S0_IDLE_CAPABLE = 1 << 21
FADT_ARM_BOOT_ARCH_PSCI_COMPLIANT = 1 << 0

MADTF_ENABLED = 1 << 0


def header(sig, length, revision):
    """36-byte ACPI table header (checksum filled by caller)."""
    return struct.pack(
        "<4sIBB6s8sI4sI",
        sig,
        length,
        revision,
        0,          # checksum
        OEM_ID,
        OEM_TBL,
        1,          # oem revision
        CREATOR,
        1,          # creator revision
    )


def fix_checksum(buf):
    b = bytearray(buf)
    b[9] = 0
    b[9] = (-sum(b)) & 0xFF
    return bytes(b)


def facs():
    b = bytearray(64)
    b[0:4] = b"FACS"
    struct.pack_into("<I", b, 4, 64)
    b[56] = 1  # version
    return fix_checksum(bytes(b))


def fact():
    """FADT rev 6 / minor 3, HW reduced, 276 bytes (matches U-Boot layout)."""
    b = bytearray(276)
    b[0:36] = header(b"FACP", 276, 6)
    b[45] = 8                               # preferred_pm_profile = Tablet
                                            # (giulia ships 8; we had 0)
    # firmware_ctrl/dsdt 32-bit left 0; patched at aml install time
    struct.pack_into("<H", b, 96, 0xFFFF)   # p_lvl2_lat: unavailable
    struct.pack_into("<H", b, 98, 0xFFFF)   # p_lvl3_lat: unavailable
    struct.pack_into("<I", b, 112,
                     FADT_FLAG_HW_REDUCED_ACPI |
                     FADT_FLAG_LOW_POWER_S0_IDLE_CAPABLE)
    # reset_reg / all PM blocks: zero (HW reduced)
    struct.pack_into("<H", b, 129, FADT_ARM_BOOT_ARCH_PSCI_COMPLIANT)
    b[131] = 3                              # minor revision (ACPI 6.3+)
    # x_firmware_ctrl / x_dsdt patched at aml install time
    struct.pack_into("<Q", b, 268, 0)       # hyp_vendor_id
    return fix_checksum(bytes(b))


# GICC subtable layout (verified 2026-11-28 against iasl 20251212 template
# and U-Boot include/acpi/acpi_table.h struct acpi_madt_gicc -- both agree):
#   0x00 type / 0x01 length / 0x02 res(2) / 0x04 cpu_if / 0x08 uid /
#   0x0C flags / 0x10 parking_proto(u32) / 0x14 perf_gsiv(u32) /
#   0x18 parked_addr / 0x20 phys_base / 0x28 gicv / 0x30 gich /
#   0x38 vgic_maint(u32) / 0x3C GICR base / 0x44 MPIDR /
#   0x4C eff_class / 0x4D res / 0x4E spe(u16) / 0x50 trbe(u16)
# NOTE: the pre-20261128 generator packed GICR at 0x38 and MPIDR at 0x40
# (both 4 bytes early) so Windows saw MPIDR=0 and GICR=0 for every CPU.
# GICC length: giulia (real SM8650 EDK2, Windows/Qualcomm-blessed) uses 0x50
# (80) with NO TRBE field. iasl 20251212 also accepts 0x52, but 80 is what
# real Qualcomm firmware ships and what the giulia DSDT pairs with -- match
# it exactly to keep Windows' per-PEU parsing on the known-good path.
GICC_LEN = 80  # 0x50: GICC up to SPE overflow (giulia-compatible)
GICC_OFF_GICR = 0x3C
GICC_OFF_MPIDR = 0x44
# Cross-checked against the giulia-acpi-archive tables (real SM8650 EDK2,
# the RedMagic-9-Pro WoA lineage) and the live DTB:
#  - vGIC maintenance interrupt 25 == giulia 0x19; DTB gic interrupts =
#    <GIC_PPI 9 8>  -> 9 + 16 = 25
#  - performance interrupt 23 == giulia 0x17; DTB pmu*-ppi = PPI 7
#    -> 7 + 16 = 23
GICC_VGIC_MAINT_GSIV = 25
GICC_PERF_GSIV = 23
# GIC ITS (giulia type 0x0F @0x17140000; DTB msi-controller@17140000 on)
GITS_BASE = 0x17140000


def gicc(i, mpidr, flags, gicr_base):
    """One GICC subtable. phys_base/gicv/gich stay 0: GICv3 uses system
    registers for the CPU interface. perf_gsiv=23 (PPI7 PMU) and
    vgic_maint=25 (PPI9) match giulia; both were 0 before."""
    e = bytearray(GICC_LEN)
    e[0] = 0x0B                             # GICC
    e[1] = GICC_LEN
    struct.pack_into("<I", e, 4, i)         # cpu interface number
    struct.pack_into("<I", e, 8, i)         # ACPI processor id
    struct.pack_into("<I", e, 12, flags)
    struct.pack_into("<I", e, 0x14, GICC_PERF_GSIV)        # perf (PPI7)
    struct.pack_into("<I", e, 0x38, GICC_VGIC_MAINT_GSIV)  # vgic (PPI9)
    struct.pack_into("<Q", e, GICC_OFF_GICR, gicr_base)
    struct.pack_into("<Q", e, GICC_OFF_MPIDR, mpidr)
    return e



def gits_entry():
    """GIC ITS (type 0x0F), giulia-compatible: DTB has a live
    msi-controller@17140000 (arm,gic-v3-its) under the GIC node."""
    e = bytearray(20)
    e[0] = 0x0F
    e[1] = 20
    struct.pack_into("<I", e, 4, 0)          # translation id
    struct.pack_into("<Q", e, 8, GITS_BASE)
    return e


def madt():
    entries = bytearray()
    for i, mpidr in enumerate(MPIDRS):
        entries += gicc(i, mpidr, MADTF_ENABLED, 0)
        # GICRBaseAddress: 0 per ACPI spec for GICv3 -- discovery goes
        # through the single GICR structure below, not per-CPU addresses.
        # (The old i*STRIDE encoding assumed slots 0..5 contiguous and
        # missed physical slots 6/7 that CPU6/CPU7 would occupy.)
    # GICD structure (type 0x0C)
    e = bytearray(24)
    e[0] = 0x0C
    e[1] = 24
    struct.pack_into("<I", e, 4, 0)          # GIC ID
    struct.pack_into("<Q", e, 8, GICD_BASE)
    e[20] = 3                                # GIC version
    entries += e
    entries += gits_entry()
    # GICR structure (type 0x0E): ONE discovery range covering all 8
    # physical slots (0x17180000..0x1739FFFF incl. the two fused slots,
    # which simply never report a redistributor in GICR_TYPER).
    e = bytearray(16)
    e[0] = 0x0E
    e[1] = 16
    struct.pack_into("<Q", e, 4, GICR_BASE)
    struct.pack_into("<I", e, 12, GICR_TOTAL)
    entries += e
    body = struct.pack("<II", 0, 0)          # local apic addr, flags
    total = 44 + len(entries)
    b = bytearray(header(b"APIC", total, 5) + body + entries)
    return fix_checksum(bytes(b))


def madt_explicit_gicr():
    """Test variant: per-CPU explicit GICRBaseAddress, NO GICR discovery
    structure (type 0x0E removed entirely).

    Purpose: isolate the 0x40000 non-standard redistributor stride. With the
    discovery structure present, Windows walks GICR_TYPER frames at its own
    pace and may mis-bind CPU0's redistributor; here every GICC carries an
    explicit physical GICR address (assumed slot mapping = MPIDR>>8, i.e.
    0x0->slot0, 0x300->slot3, ... 0x700->slot7) and there is nothing left
    for Windows to scan.

    CPU0 is the only ENABLED GICC so the boot stays single-core even if the
    BCD 'numproc 1' element is absent (it was dropped from BCD-final); the
    other five cores stay present-but-disabled with their assumed slot
    addresses for documentation.
    """
    entries = bytearray()
    for i, mpidr in enumerate(MPIDRS):
        slot = mpidr >> 8                       # assumed physical GICR slot
        gicr = GICR_BASE + slot * GICR_STRIDE
        entries += gicc(i, mpidr,
                        MADTF_ENABLED if i == 0 else 0,
                        gicr)                   # explicit GICR base
    # GICD structure (type 0x0C) -- kept.
    e = bytearray(24)
    e[0] = 0x0C
    e[1] = 24
    struct.pack_into("<I", e, 4, 0)             # GIC ID
    struct.pack_into("<Q", e, 8, GICD_BASE)
    e[20] = 3                                   # GIC version
    entries += e
    entries += gits_entry()
    # NOTE: deliberately NO ACPI_MADT_TYPE_GENERIC_REDISTRIBUTOR entry.
    body = struct.pack("<II", 0, 0)             # local apic addr, flags
    total = 44 + len(entries)
    b = bytearray(header(b"APIC", total, 5) + body + entries)
    return fix_checksum(bytes(b))


def gtdt():
    b = bytearray(104)
    b[0:36] = header(b"GTDT", 104, 3)
    # "not implemented" sentinel (ACPI 6.5 5.2.24; giulia uses the same).
    # 0 would read as a valid physical address 0 -- Windows may map it.
    struct.pack_into("<Q", b, 36, 0xFFFFFFFFFFFFFFFF)   # counter block
    struct.pack_into("<Q", b, 80, 0xFFFFFFFFFFFFFFFF)   # counter read block
    # spec: 36 counter_block(8) / 44 reserved(4) / 48 sec_gsid / 52 sec_flags /
    #       56 nel1_gsid / 60 flags / 64 virt_gsid / 68 flags /
    #       72 el2_gsid / 76 flags / 80 counter_read(8) / 88 pt_count /
    #       92 pt_offset / 96 virtual EL2 gsid / 100 flags
    struct.pack_into("<I", b, 48, GSIV_SEC_EL1)   # secure EL1
    struct.pack_into("<I", b, 52, GTDT_FLAG)      # level, active-low, always-on
    struct.pack_into("<I", b, 56, GSIV_EL1)       # non-secure EL1
    struct.pack_into("<I", b, 60, GTDT_FLAG)
    struct.pack_into("<I", b, 64, GSIV_VIRT)      # virtual
    struct.pack_into("<I", b, 68, GTDT_FLAG)
    struct.pack_into("<I", b, 72, GSIV_EL2)       # EL2 (hypervisor)
    struct.pack_into("<I", b, 76, GTDT_FLAG)
    # cnt_ctrl_base / cnt_read_base = 0: CP15 arch timer only
    return fix_checksum(bytes(b))


def name_seg(s):
    assert len(s) == 4, s
    return s.encode()


def pkg_len(total_len):
    """AML PkgLength encoding, includes the length bytes themselves.
    Spec: byte0[7:6]=n_extra, byte0[3:0]=low nibble, then 8 bits per extra
    byte shifted by 4/12/20 (NOT 6-bit chunks)."""
    if total_len < 64:
        return bytes([total_len & 0x3F])
    nbytes = 2 if total_len < 4096 else 3
    out = [(total_len & 0x0F) | ((nbytes - 1) << 6)]
    out += [(total_len >> (4 + 8 * i)) & 0xFF for i in range(nbytes - 1)]
    return bytes(out)


def device(name, uid):
    """Device(name){ Name(_HID,"ACPI0007") Name(_UID,uid) } -> bytes"""
    hid = bytes([0x08]) + b"_HID" + bytes([0x0D]) + b"ACPI0007\x00"
    uid_op = bytes([0x08]) + b"_UID" + bytes([0x0C]) + struct.pack("<I", uid)
    body = hid + uid_op
    dev_len = 1 + 4 + len(body)   # pkglen byte + nameseg + body
    return bytes([0x5B, 0x82]) + pkg_len(dev_len) + name_seg(name) + body


def dsdt():
    devs = b""
    for i, mpidr in enumerate(MPIDRS):
        # CPU0..CPU7 named by MPIDR nibble so logs are unambiguous
        devs += device(f"CPU{mpidr >> 8:X}", i)
    scope_body = devs
    # Scope(\_SB_): 0x10 pkglen "\_SB_" body
    scope_len = 2 + 5 + len(scope_body)
    scope = bytes([0x10]) + pkg_len(scope_len) + b"\x5C_SB_" + scope_body
    total = 36 + len(scope)
    return fix_checksum(header(b"DSDT", total, 2) + scope)


def summarize_apic(buf):
    """Parse a finished APIC.aml and print an entry-level summary."""
    length, rev = struct.unpack_from("<IB", buf, 4)
    csum_ok = sum(buf) % 256 == 0
    print(f"APIC.aml: length={length} revision={rev} checksum="
          f"{'OK' if csum_ok else 'BAD'} "
          f"(bytes={len(buf)})")
    off = 44  # MADT: 36-byte header + local_apic_addr(4) + flags(4)
    while off < length:
        etype, elen = struct.unpack_from("<BB", buf, off)
        if elen < 2 or off + elen > length:
            print(f"  @0x{off:02x}: MALFORMED entry len {elen}")
            break
        if etype == 0x0B:  # GICC
            uid = struct.unpack_from("<I", buf, off + 8)[0]
            flags = struct.unpack_from("<I", buf, off + 12)[0]
            gicr = struct.unpack_from("<Q", buf, off + GICC_OFF_GICR)[0]
            mpidr = struct.unpack_from("<Q", buf, off + GICC_OFF_MPIDR)[0]
            print(f"  GICC  uid={uid} mpidr=0x{mpidr:03X} "
                  f"flags={flags:#x} len={elen} "
                  f"gicr_base={gicr:#x}")
        elif etype == 0x0C:  # GICD
            gid = struct.unpack_from("<I", buf, off + 4)[0]
            base = struct.unpack_from("<Q", buf, off + 8)[0]
            ver = buf[off + 20]
            print(f"  GICD  id={gid} base={base:#x} version=v{ver}")
        elif etype == 0x0E:  # GICR
            base = struct.unpack_from("<Q", buf, off + 4)[0]
            span = struct.unpack_from("<I", buf, off + 12)[0]
            print(f"  GICR  discovery base={base:#x} span={span:#x} "
                  f"(slots={span // GICR_STRIDE} x stride {GICR_STRIDE:#x})")
        else:
            print(f"  @0x{off:02x}: type {etype:#04x} len {elen}")
        off += elen
    assert off == length, "MADT entries do not fill the declared length"


def main():
    import argparse
    import os
    ap = argparse.ArgumentParser()
    ap.add_argument("--single-core", action="store_true",
                    help="emit only APIC_cpu0_explicit_gicr.aml "
                         "(explicit GICR bases, no GICR discovery struct)")
    args = ap.parse_args()

    out = os.path.dirname(os.path.abspath(__file__))
    if args.single_core:
        fn = "APIC_cpu0_explicit_gicr.aml"
        data = madt_explicit_gicr()
        path = os.path.join(out, fn)
        with open(path, "wb") as f:
            f.write(data)
        hl = struct.unpack_from("<I", data, 4)[0]
        assert hl == len(data), f"{fn}: header length {hl} != {len(data)}"
        csum = sum(data) % 256
        assert csum == 0, f"{fn}: checksum {csum} != 0"
        print(f"{fn}: {len(data)} bytes, checksum = {csum} (OK)")
        summarize_apic(data)
        return
    tables = {
        "FACP.aml": fact(),
        "APIC.aml": madt(),
        "GTDT.aml": gtdt(),
        "DSDT.aml": dsdt(),
        "FACS.aml": facs(),
    }
    for fn, data in tables.items():
        with open(os.path.join(out, fn), "wb") as f:
            f.write(data)
        # self-check: header length must equal file size
        hl = struct.unpack_from("<I", data, 4)[0]
        assert hl == len(data), f"{fn}: header length {hl} != {len(data)}"
        assert sum(data) % 256 == 0, f"{fn}: checksum mismatch"
        print(f"{fn}: {len(data)} bytes, checksum ok")
    summarize_apic(open(os.path.join(out, "APIC.aml"), "rb").read())


if __name__ == "__main__":
    main()
