#!/usr/bin/env python3
"""Finish the image build that was killed right after wimlib split.

Stage dir images/.tb710_iso_stage_oo345rok/esp already holds the extracted ISO
payload + patched boot.wim + install.swm/install2.swm; only the package files
and the FAT32 pack step were left over. Re-running build_super_esp.py would
redo ~5 min of ISO extraction for nothing.
"""
import os
import shutil
import sys

PKG = "/run/media/asus/Work/PadProGT/out-woa/tb710fu-woa-uefi-20261211"
STAGE = os.path.join(PKG, "images/.tb710_iso_stage_oo345rok/esp")
OUT = os.path.join(PKG, "images/super_esp.img")

sys.path.insert(0, os.path.join(PKG, "scripts"))
import build_super_esp as b  # noqa: E402

scripts = os.path.join(PKG, "scripts/winpe")
for name in ("INSTALL_WIN11.BAT", "SetupComplete.cmd", "unattend.xml"):
    b.copy_writable(os.path.join(scripts, name), os.path.join(STAGE, "WIN11", name))

with open(os.path.join(STAGE, "WIN11", "INDEX.TXT"), "w", encoding="ascii") as f:
    f.write("1\r\n")

drv = os.path.join(STAGE, "TB710_DRIVERS")
if not os.path.isdir(drv):
    shutil.copytree(os.path.join(PKG, "drivers"), drv)

b.copy_writable(os.path.join(PKG, "firmware/mu-p1-win11.bin"),
                os.path.join(STAGE, "EFI/WOA/mu-p1-win11.bin"))

b.build_fat32_4kn_sparse(STAGE, OUT)
print("RESUMED BUILD DONE")
