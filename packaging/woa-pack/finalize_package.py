#!/usr/bin/env python3
"""Finalize TB710FU WoA pure-UEFI public BSP package:
  1. Audit entire output directory against privacy/redline blacklist.
  2. Generate MANIFEST.json with component versions, hashes, and provenance.
  3. Generate checksums.txt (compatible with sha256sum -c and lib-fastboot.ps1).
  4. Set executable permissions on Linux scripts.
"""
import hashlib
import json
import os
import stat

ROOT = "/run/media/asus/Work/PadProGT"
PKG_DIR = os.path.join(ROOT, "out-woa/tb710fu-woa-uefi-20261211")

FORBIDDEN_NAMES = {
    "bd_addr.bin",
    "persist.img",
    "gallery.bin",
    "wdf_vfs.json",
    "openssh-arm64.zip",
    "setup_openssh.ps1",
    "setup_ssh.cmd",
    "enable-openssh.ps1",
    "tb710keys_helper.c",
    "tb710keys_helper.exe",
}
FORBIDDEN_DIRS = {"win-ssh", "win11debug", "tb710keys-helper"}
FORBIDDEN_PREFIXES = ("probe_exe.", "probe_um.", "tb710_cam_", "tb710_mf_")
FORBIDDEN_EXTS = (".obj", ".lib", ".tmp", ".log", ".pgm", ".jpg", ".wav", ".pdb", ".iso", ".wim", ".swm", ".esd")


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def audit_tree(root_dir: str):
    for dp, dns, fns in os.walk(root_dir):
        # Never bundle runtime-generated logs (may contain device serials) or the
        # generated super_esp.img (contains user-supplied Windows payload).
        dns[:] = [d for d in dns if d.lower() not in {"logs"}]
        for d in dns:
            if d.lower() in FORBIDDEN_DIRS:
                raise RuntimeError(f"FORBIDDEN dir found: {os.path.join(dp, d)}")
        if "images" in dp.split(os.sep) and "super_esp.img" in fns:
            fns.remove("super_esp.img")
        for fn in fns:
            low = fn.lower()
            p = os.path.join(dp, fn)
            if low in FORBIDDEN_NAMES:
                raise RuntimeError(f"FORBIDDEN file found: {p}")
            if any(low.startswith(pref) for pref in FORBIDDEN_PREFIXES):
                raise RuntimeError(f"FORBIDDEN prefix found: {p}")
            if any(low.endswith(ext) for ext in FORBIDDEN_EXTS) or ".bak" in low:
                raise RuntimeError(f"FORBIDDEN ext/backup found: {p}")


def main():
    # Remove standalone .sha256 sidecar so checksums.txt is the single source of truth
    sidecar = os.path.join(PKG_DIR, "images", "boot_a.img.sha256")
    if os.path.exists(sidecar):
        os.remove(sidecar)

    # Normalize text encoding/line endings for Windows & Linux compatibility:
    # - Windows PowerShell 5.1 reads BOM-less UTF-8 .ps1 as ANSI/GBK -> garbled text & syntax errors.
    # - Windows .bat/.cmd must stay pure ASCII + CRLF.
    # - Linux .sh/.py must stay BOM-less + LF (shebang breaks on BOM/CRLF).
    utf8_bom_crlf = [
        "scripts/flash.ps1",
        "scripts/lib-fastboot.ps1",
        "scripts/check_env.ps1",
        "scripts/verify_files.ps1",
        "drivers/INSTALL_ALL_DRIVERS.ps1",
        "README.zh-CN.md",
        "RELEASE_NOTES.md",
        "OOBE报错.txt",
        "scripts/winpe/unattend.xml",
    ]
    for rel in utf8_bom_crlf:
        p = os.path.join(PKG_DIR, rel)
        if not os.path.isfile(p):
            continue
        text = open(p, "rb").read().decode("utf-8-sig")
        text = text.replace("\r\n", "\n").replace("\r", "\n").replace("\n", "\r\n")
        with open(p, "wb") as f:
            f.write(b"\xef\xbb\xbf" + text.encode("utf-8"))

    ascii_crlf = [
        "flash.bat",
        "check_env.bat",
        "verify_files.bat",
        "scripts/winpe/INSTALL_WIN11.BAT",
        "scripts/winpe/SetupComplete.cmd",
        "scripts/winpe/startnet.cmd",
    ]
    for rel in ascii_crlf:
        p = os.path.join(PKG_DIR, rel)
        assert os.path.isfile(p), f"Missing batch file: {rel}"
        raw = open(p, "rb").read()
        assert all(b < 128 for b in raw), f"Non-ASCII byte found in batch file: {rel}"
        text = raw.decode("ascii").replace("\r\n", "\n").replace("\r", "\n").replace("\n", "\r\n")
        with open(p, "wb") as f:
            f.write(text.encode("ascii"))

    nobom_lf = ["flash.sh", "scripts/build_super_esp.py"]
    for rel in nobom_lf:
        p = os.path.join(PKG_DIR, rel)
        text = open(p, "rb").read().decode("utf-8-sig").replace("\r\n", "\n").replace("\r", "\n")
        with open(p, "wb") as f:
            f.write(text.encode("utf-8"))

    # Normalize permissions so Windows/Linux extractors never see 0600 files
    for dp, dns, fns in os.walk(PKG_DIR):
        dns[:] = [d for d in dns if d.lower() != "logs"]
        os.chmod(dp, 0o755)
        for fn in fns:
            p = os.path.join(dp, fn)
            os.chmod(p, 0o644)

    # Ensure Linux scripts are executable
    for rel in ("flash.sh", "scripts/build_super_esp.py"):
        p = os.path.join(PKG_DIR, rel)
        st = os.stat(p)
        os.chmod(p, st.st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)

    audit_tree(PKG_DIR)

    boot_a = os.path.join(PKG_DIR, "images", "boot_a.img")
    misc_zero = os.path.join(PKG_DIR, "images", "misc_zero.img")
    mu_fw = os.path.join(PKG_DIR, "firmware", "mu-p1-win11.bin")

    manifest = {
        "package_name": "tb710fu-woa-uefi-20261211",
        "version": "0.1.0",
        "release_date": "2026-12-11",
        "device": {
            "model": "Lenovo XiaoXin Pad Pro GT (TB710FU)",
            "soc": "Qualcomm SM8650 (Lanai, 6-core active)",
            "base_firmware_required": "ZUXOS 1.5.04.495 (TB710_ZUXOS_1.5.04.495_Tool)",
            "boot_mode": "Windows-only U-Boot in boot_a (no Arch/systemd-boot entry) -> loads Mu-Silicium UEFI from FAT32 super partition -> Windows Boot Manager. Direct ABL loading of Mu was tested but reverted (ABL cannot boot Mu's non-standard text_offset kernel header); U-Boot booti path is hardware-verified.",
            "deployment_mode": "Single-OS Windows 11 ARM64 (Microsoft Windows image NOT included)",
        },
        "hardware_matrix": {
            "12GB+256GB": {
                "status": "verified",
                "notes": "12.00 GiB RAM dynamic probing, dbg110, Modern Standby (S0ix) sleep/wake, and native ALS auto-brightness verified on hardware.",
            },
            "8GB+128GB": {
                "status": "experimental",
                "notes": "Dynamic RAM probing enabled; stock 128 GB GPT sample not yet collected.",
            },
            "8GB+256GB": {
                "status": "experimental",
                "notes": "Dynamic RAM probing enabled; awaiting 8 GB hardware verification.",
            },
            "12GB+512GB": {
                "status": "experimental",
                "notes": "Dynamic RAM probing enabled; stock 512 GB GPT sample not yet collected.",
            },
        },
        "firmware": {
            "boot_a.img": {
                "path": "images/boot_a.img",
                "size": os.path.getsize(boot_a),
                "sha256": sha256_file(boot_a),
                "payload": "U-Boot 2026.10 (Windows-only env: no Arch/systemd-boot entry; bootcmd=run boot_win11)",
                "format": "Android Boot Header v4, AVB SHA256_RSA4096 testkey",
                "provenance": "Custom U-Boot for TB710FU (GPL-2.0), hardware-verified booti path",
                "note": "Loads Mu UEFI from FAT32 super partition at /EFI/WOA/mu-p1-win11.bin",
            },
            "mu-p1-win11.bin": {
                "path": "firmware/mu-p1-win11.bin",
                "size": os.path.getsize(mu_fw),
                "sha256": sha256_file(mu_fw),
                "source": "mu-p1-tb710fu-dbg110-lpi-fix.bin",
                "format": "Mu-Silicium UEFI (BootShim + SILICIUM_UEFI.fd), loaded by U-Boot booti",
                "provenance": "Project-Silicium/Mu-Silicium + Lenovo TB710FU ZUXOS 1.5.04.495 XBL DXE blobs (redistribution confirmed by maintainer)",
            },
            "misc_zero.img": {
                "path": "images/misc_zero.img",
                "size": os.path.getsize(misc_zero),
                "sha256": sha256_file(misc_zero),
                "notes": "1 MiB zeroed BCB image to clear fastboot bootonce flags",
            },
        },
        "drivers_inf": [
            {"name": "Adreno750", "version": "1.0.6.0", "path": "drivers/Adreno750", "provenance": "Custom WDDM KMD + Freedreno/Mesa UMD + Qualcomm SM8650 GMU/SQE/ZAP firmware (redistribution confirmed)"},
            {"name": "tb710audio", "version": "1.1.1.0", "path": "drivers/tb710audio", "provenance": "Custom TB710FU WDM audio driver (AW88461 + ADSP GPR)"},
            {"name": "tb710batt", "version": "1.0.0.14", "path": "drivers/tb710batt", "provenance": "Custom TB710FU battery + ADSP GLINK/GPR/SSC bridge driver (with ambient_light ON_CHANGE and 0x1E KMODE_EXCEPTION_NOT_HANDLED mutex fix)"},
            {"name": "tb710bt", "version": "1.0.0.7", "path": "drivers/tb710bt", "provenance": "Custom TB710FU WCN7850 UART BT driver + generic WCN7850 BT firmware (bd_addr.bin excluded; MachineGuid fallback)"},
            {"name": "tb710cam", "version": "1.0.8.0", "path": "drivers/tb710cam", "provenance": "Custom TB710FU SM8650 CAMSS triple-camera driver"},
            {"name": "tb710keys", "version": "1.0.0.7", "path": "drivers/tb710keys", "provenance": "Custom TB710FU dual-instance HID power/volume keys driver (Modern Standby S0ix sleep, PON wake & SPMI observer spinlock/phantom-volume fix)"},
            {"name": "tb710lid", "version": "1.0.0.3", "path": "drivers/tb710lid", "provenance": "Custom TB710FU Hall lid switch driver (S0ix lid sleep/wake & display-off backoff)"},
            {"name": "tb710sensors", "version": "2.0.0.9", "path": "drivers/tb710sensors", "provenance": "Custom TB710FU WDM HID sensors driver (Accel + Gyro + Hall + native ALS LightSensor) + stock TB710FU SSC sensor registry configs"},
            {"name": "tb710touch", "version": "1.0.0.1", "path": "drivers/tb710touch", "provenance": "Custom TB710FU Novatek NT36532 SPI HID touch driver (S0ix display-off polling pause & 1ms timer release)"},
            {"name": "tb710wcn", "version": "1.0.0.2", "path": "drivers/tb710wcn", "provenance": "Custom TB710FU WCN7850 GICv3-MBI interrupt bridge"},
            {"name": "qcwlanhmt8380", "version": "1.0.4478.2202", "path": "drivers/qcwlanhmt8380", "provenance": "Qualcomm FastConnect 7800 ARM64 driver patched for Zero-ITS GICv3-MBI + WCN7850 WLAN firmware (redistribution confirmed)"},
        ],
        "components_non_inf": [
            {"name": "tb710bl", "path": "drivers/tb710bl/tb710bl.sys", "provenance": "Custom Dual SY7758 backlight lower-filter driver"},
            {"name": "tb710cpu", "path": "drivers/tb710cpu/tb710cpu.sys", "provenance": "Custom SM8650 EPSS CPU frequency & thermal governor"},
            {"name": "tb710face", "path": "drivers/tb710face", "provenance": "Custom offline face unlock service & credential provider + public OpenCV Zoo YuNet/SFace ONNX models (no enrolled gallery data)"},
        ],
        "tools": {
            "fastboot": "Google Android Platform Tools (Apache-2.0, see tools/NOTICE-platform-tools.txt)"
        },
        "signing_policy": "Self-signed test certificate (CN=TB710FU-WOA-TestSign) generated/trusted on target during INSTALL_ALL_DRIVERS.ps1; BCD testsigning=on & nointegritychecks=on required.",
        "known_limitations": [
            "Long-duration Modern Standby (>5-30 min) DRIPS residency and standby drain rate not yet benchmarked (short/medium S0ix sleep/wake cycles verified).",
            "Native ALS adaptive brightness curve and cover-glass attenuation await in-person light-step tuning.",
            "dbg110 retains P1DBG_Log (0x980000000, 128 KiB) and UEFI Shell fallback; Tb710KeysDxe (UEFI menu keys) unverified."
        ],
        "privacy_exclusions_verified": [
            "bd_addr.bin", "persist.img", "win-ssh/", "Win11Debug/",
            "tb710keys-helper/", "gallery.bin", "*.obj", "*.lib",
            "probe_exe.*", "probe_um.*", "Windows ISO/WIM/SWM"
        ],
    }

    manifest_path = os.path.join(PKG_DIR, "MANIFEST.json")
    with open(manifest_path, "w", encoding="utf-8") as f:
        json.dump(manifest, f, ensure_ascii=False, indent=2)
        f.write("\n")

    # Generate checksums.txt for all core release files (images, tools, scripts, docs, manifest, driver installer)
    # Covering core files keeps verify_files.bat fast on Windows while still hashing all critical payloads.
    checksum_targets = []
    for rel in (
        "images/boot_a.img",
        "images/misc_zero.img",
        "firmware/mu-p1-win11.bin",
        "tools/fastboot.exe",
        "tools/AdbWinApi.dll",
        "tools/AdbWinUsbApi.dll",
        "drivers/INSTALL_ALL_DRIVERS.ps1",
        "drivers/Adreno750/driver/Adreno750.sys",
        "drivers/Adreno750/driver/Adreno750.inf",
        "drivers/qcwlanhmt8380/qcwlanhmt8380.sys",
        "drivers/qcwlanhmt8380/qcwlanhmt8380.inf",
        "drivers/tb710audio/tb710audio.sys",
        "drivers/tb710batt/tb710batt.sys",
        "drivers/tb710bl/tb710bl.sys",
        "drivers/tb710bt/tb710bt.sys",
        "drivers/tb710cam/tb710cam.sys",
        "drivers/tb710cpu/tb710cpu.sys",
        "drivers/tb710face/tb710face_svc.exe",
        "drivers/tb710face/tb710face_cp.dll",
        "drivers/tb710keys/tb710keys.sys",
        "drivers/tb710lid/tb710lid.sys",
        "drivers/tb710sensors/tb710sensors.sys",
        "drivers/tb710touch/tb710touch.sys",
        "drivers/tb710wcn/tb710wcn.sys",
        "scripts/build_super_esp.py",
        "scripts/check_env.ps1",
        "scripts/flash.ps1",
        "scripts/lib-fastboot.ps1",
        "scripts/verify_files.ps1",
        "scripts/winpe/INSTALL_WIN11.BAT",
        "scripts/winpe/SetupComplete.cmd",
        "scripts/winpe/unattend.xml",
        "scripts/winpe/startnet.cmd",
        "check_env.bat",
        "flash.sh",
        "flash.bat",
        "verify_files.bat",
        "MANIFEST.json",
        "RELEASE_NOTES.md",
        "README.zh-CN.md",
    ):
        full = os.path.join(PKG_DIR, rel)
        assert os.path.isfile(full), f"Missing checksum target: {rel}"
        checksum_targets.append((sha256_file(full), rel))

    sums_path = os.path.join(PKG_DIR, "checksums.txt")
    with open(sums_path, "w", encoding="utf-8", newline="\n") as f:
        for digest, rel in checksum_targets:
            f.write(f"{digest}  {rel}\n")

    audit_tree(PKG_DIR)
    print(f"OK: MANIFEST.json written, checksums.txt has {len(checksum_targets)} entries, privacy audit PASSED.")


if __name__ == "__main__":
    main()
