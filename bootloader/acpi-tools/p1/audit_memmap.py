#!/usr/bin/env python3
"""audit_memmap.py - audit the [WOA-MEM] memory map dump from p1-memmap.log

Parses the serial log captured during the P1 memdbg pull (boot_uefi_woa_acpi_p1_memdbg)
and checks the final EFI memory map U-Boot handed to winload.efi for:

  1. descriptors sorted ascending by PhysicalStart, no overlapping ranges
  2. EFI_RUNTIME_SERVICES_CODE/DATA alignment (4 KiB page / 64 KiB virtual-mapping
     granularity required by the UEFI spec on AArch64)
  3. leakage of Gunyah/protected regions into Conventional or BootServices* memory
     (hyp@80000000, pvmfw@824a0000, trust-ui-vm@f3800000, oem-vm@f7c00000,
     splash_region@d5100000 - sizes taken from sm8650.dtsi / sm8650-lenovo-tb710fu.dts,
     all no-map in the control FDT and carved out via efi_carve_out_dt_rsv())

Exit code: 0 = all checks pass, 1 = at least one finding.

Usage: python3 audit_memmap.py [LOGFILE]  (default: captures/p1-memmap.log)
"""
import re
import sys
import os

EFI_PAGE = 0x1000
GRAN64K = 0x10000

# efi_memory.c type_names[] order (matches enum efi_memory_type)
TYPE_NAMES = {
    0: "reserved", 1: "loader_code", 2: "loader_data", 3: "bs_code",
    4: "bs_data", 5: "rt_code", 6: "rt_data", 7: "conventional",
    8: "unusable", 9: "acpi_reclaim", 10: "acpi_nvs", 11: "mmio",
    12: "mmio_port", 13: "pal_code", 14: "persistent", 15: "unaccepted",
}
MEM_TYPES_RUNTIME = (5, 6)              # EFI_RUNTIME_SERVICES_CODE/DATA
MEM_TYPES_ALLOCATABLE = (1, 2, 3, 4, 7)  # anything Windows may grab

# Protected physical ranges (start, size, label). no-map in the control FDT.
PROTECTED = [
    (0x80000000, 0x00e00000, "hyp@80000000"),
    (0x824a0000, 0x00100000, "pvmfw@824a0000"),
    (0xf3800000, 0x04400000, "trust-ui-vm@f3800000"),
    (0xf7c00000, 0x04c00000, "oem-vm@f7c00000"),
    (0xd5100000, 0x01900000, "splash_region@d5100000"),
]

LINE_RE = re.compile(
    r"\[WOA-MEM\]\s+type=(\d+)\s+(\S+)\s+start=0x([0-9a-fA-F]+)\s+"
    r"pages=0x([0-9a-fA-F]+)\s+end=0x([0-9a-fA-F]+)\s+attr=0x([0-9a-fA-F]+)")
META_RE = re.compile(r"\[WOA-MEM\]\s+begin\s+key=(0x[0-9a-fA-F]+)\s+desc_size=(0x[0-9a-fA-F]+)")

EFI_MEMORY_RUNTIME = 0x8000000000000000


def parse(path):
    descs, meta = [], []
    with open(path, "r", errors="replace") as f:
        for ln, line in enumerate(f, 1):
            m = META_RE.search(line)
            if m:
                meta.append((ln, int(m.group(1), 16), int(m.group(2), 16)))
            m = LINE_RE.search(line)
            if m:
                descs.append({
                    "line": ln,
                    "type": int(m.group(1)),
                    "name": m.group(2),
                    "start": int(m.group(3), 16),
                    "pages": int(m.group(4), 16),
                    "end": int(m.group(5), 16),
                    "attr": int(m.group(6), 16),
                })
    return meta, descs


def overlap(a0, a1, b0, b1):
    return max(a0, b0) < min(a1, b1)


def main():
    log = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        os.path.dirname(os.path.abspath(__file__)), "captures", "p1-memmap.log")
    if not os.path.exists(log):
        print(f"ERROR: log not found: {log}")
        return 2

    meta, descs = parse(log)
    print(f"log            : {log}")
    print(f"[WOA-MEM] begin: {len(meta)} header line(s)")
    for ln, key, dsize in meta:
        print(f"  line {ln}: key={key:#x} desc_size={dsize:#x}")
    print(f"descriptors    : {len(descs)}")
    if not descs:
        print("ERROR: no [WOA-MEM] descriptors found in log "
              "(EBS may not have succeeded, or capture truncated)")
        return 2

    findings = []

    # --- check 1: ordering + overlaps -------------------------------------
    prev = None
    for d in descs:
        if prev is not None:
            if d["start"] < prev["start"]:
                findings.append(
                    f"NOT SORTED: line {d['line']} start {d['start']:#x} < previous "
                    f"start {prev['start']:#x}")
            if overlap(prev["start"], prev["end"], d["start"], d["end"]):
                findings.append(
                    f"OVERLAP: line {prev['line']} "
                    f"{prev['start']:#x}-{prev['end']:#x} ({prev['name']}) overlaps "
                    f"line {d['line']} {d['start']:#x}-{d['end']:#x} ({d['name']})")
        prev = d

    # --- check 2: RT code/data alignment ----------------------------------
    for d in descs:
        if d["type"] in MEM_TYPES_RUNTIME:
            if d["start"] % EFI_PAGE:
                findings.append(
                    f"RT ALIGN 4K: line {d['line']} {d['name']} start "
                    f"{d['start']:#x} not 4 KiB aligned")
            if d["start"] % GRAN64K:
                findings.append(
                    f"RT ALIGN 64K: line {d['line']} {d['name']} start "
                    f"{d['start']:#x} not 64 KiB aligned "
                    f"(virtual-mapping granularity, spec violation on AArch64)")
            if not (d["attr"] & EFI_MEMORY_RUNTIME):
                findings.append(
                    f"RT ATTR: line {d['line']} {d['name']} attr "
                    f"{d['attr']:#x} missing EFI_MEMORY_RUNTIME bit")
            print(f"  RT region    : {d['name']:14s} {d['start']:#x}-{d['end']:#x} "
                  f"attr={d['attr']:#x} "
                  f"4k={'Y' if d['start'] % EFI_PAGE == 0 else 'N'} "
                  f"64k={'Y' if d['start'] % GRAN64K == 0 else 'N'}")

    # --- check 3: protected region leakage --------------------------------
    for p0, psize, label in PROTECTED:
        p1 = p0 + psize
        hit = [d for d in descs
               if d["type"] in MEM_TYPES_ALLOCATABLE
               and overlap(p0, p1, d["start"], d["end"])]
        for d in hit:
            severity = "LEAK" if d["type"] in (7, 4) else "leak(loader)"
            findings.append(
                f"{severity}: {label} {p0:#x}-{p1:#x} overlaps "
                f"line {d['line']} type={d['type']} {d['name']} "
                f"{d['start']:#x}-{d['end']:#x}")
        if not hit:
            covered = [d for d in descs if overlap(p0, p1, d["start"], d["end"])]
            kinds = ",".join(f"{d['type']}({d['name']})" for d in covered)
            print(f"  protected OK : {label:26s} {p0:#x}-{p1:#x} "
                  f"covered by: {kinds or 'NOT PRESENT IN MAP'}")
        else:
            print(f"  protected BAD: {label:26s} {p0:#x}-{p1:#x} "
                  f"overlaps allocatable memory!")

    # --- summary ----------------------------------------------------------
    print()
    if findings:
        print(f"== {len(findings)} FINDING(S) ==")
        for f in findings:
            print(f"  !! {f}")
        return 1

    print("== ALL CHECKS PASS ==")
    print(f"  {len(descs)} descriptors, sorted ascending, no overlaps")
    print(f"  RT code/data aligned and flagged EFI_MEMORY_RUNTIME")
    print(f"  no protected-region leakage into allocatable memory")
    return 0


if __name__ == "__main__":
    sys.exit(main())
