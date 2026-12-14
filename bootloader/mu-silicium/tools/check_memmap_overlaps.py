#!/usr/bin/env python3
"""MemoryMapLib.c 全表零重叠自检（tb710fuPkg）。

解析 Platforms/Lenovo/tb710fuPkg/Library/MemoryMapLib/MemoryMapLib.c 的
内存描述符表（去 // 注释后），按基址排序两两比对区间重叠；
并断言 P1DBG 日志 slab 不越过 BootShim 加载地址 0x980100000。

用法: python3 check_memmap_overlaps.py [MemoryMapLib.c路径]
"""
import re
import sys

DEFAULT_PATH = "/run/media/asus/Work/PadProGT/work/woa-mu/Mu-Silicium/Platforms/Lenovo/tb710fuPkg/Library/MemoryMapLib/MemoryMapLib.c"
BOOTSHIM_ADDR = 0x980100000


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else DEFAULT_PATH
    text = open(path).read()
    text = re.sub(r"//[^\n]*", "", text)  # 去行注释
    text = re.sub(r"/\*.*?\*/", "", text, flags=re.S)  # 去块注释

    # 形如 {"Name", 0xBASE, 0xLEN, ...}
    entries = re.findall(
        r'\{\s*"([^"]+)"\s*,\s*(0x[0-9A-Fa-f]+)\s*,\s*(0x[0-9A-Fa-f]+)\s*,',
        text,
    )
    regions = [(n, int(b, 16), int(l, 16)) for n, b, l in entries]
    print(f"parsed {len(regions)} entries from {path}")

    regions.sort(key=lambda r: r[1])
    overlaps = 0
    for (n1, b1, l1), (n2, b2, l2) in zip(regions, regions[1:]):
        e1 = b1 + l1
        if e1 > b2:
            print(f"  OVERLAP: {n1} [{b1:#x}..{e1:#x}) vs {n2} [{b2:#x}..{b2 + l2:#x})")
            overlaps += 1

    # 边界断言: P1DBG slab 必须完整落在 BootShim 之下
    for n, b, l in regions:
        if n == "P1DBG_Log":
            end = b + l
            assert end <= BOOTSHIM_ADDR, (
                f"P1DBG_Log end {end:#x} collides with BootShim {BOOTSHIM_ADDR:#x}"
            )
            print(f"P1DBG_Log: [{b:#x}..{end:#x}) = {l // 1024} KiB, "
                  f"below BootShim {BOOTSHIM_ADDR:#x} OK")
        if n == "UEFI_FD":
            print(f"UEFI_FD: [{b:#x}..{b + l:#x}) = {l // 1024} KiB")

    print(f"RESULT: {overlaps} overlaps")
    sys.exit(1 if overlaps else 0)


if __name__ == "__main__":
    main()
