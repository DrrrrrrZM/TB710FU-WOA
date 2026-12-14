#!/usr/bin/env python3
"""Whitelist-only staging of TB710FU WoA drivers, firmware, and non-INF components.

Strictly excludes personal/device-unique/debug artifacts:
  bd_addr.bin, persist.img, win-ssh, Win11Debug, tb710keys-helper, gallery.bin,
  *.obj, *.lib, probe_exe.*, probe_um.*, *.bak*, *.pgm, *.jpg, *.wav, *.log.
"""
import hashlib
import json
import os
import shutil
import sys

ROOT = "/run/media/asus/Work/PadProGT"
OUT_ROOT = os.path.join(ROOT, "out-woa/tb710fu-woa-uefi-20261211")
DRV_OUT = os.path.join(OUT_ROOT, "drivers")

FORBIDDEN_NAMES = {
    "bd_addr.bin",
    "persist.img",
    "gallery.bin",
    "wdf_vfs.json",
}
FORBIDDEN_PREFIXES = ("probe_exe.", "probe_um.", "tb710_cam_", "tb710_mf_")
FORBIDDEN_EXTS = (".obj", ".lib", ".tmp", ".log", ".pgm", ".jpg", ".wav", ".pdb")


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def check_safe(name: str):
    low = name.lower()
    if low in FORBIDDEN_NAMES:
        raise RuntimeError(f"FORBIDDEN file staged: {name}")
    if any(low.startswith(p) for p in FORBIDDEN_PREFIXES):
        raise RuntimeError(f"FORBIDDEN prefix staged: {name}")
    if any(low.endswith(e) for e in FORBIDDEN_EXTS) or ".bak" in low:
        raise RuntimeError(f"FORBIDDEN ext/backup staged: {name}")


def copy_one(src_rel: str, dst_rel: str):
    src = os.path.join(ROOT, src_rel)
    if not os.path.isfile(src):
        raise FileNotFoundError(f"Missing source file: {src}")
    check_safe(os.path.basename(src))
    check_safe(os.path.basename(dst_rel))
    dst = os.path.join(DRV_OUT, dst_rel)
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


def copy_tree_clean(src_rel: str, dst_rel: str):
    src_dir = os.path.join(ROOT, src_rel)
    if not os.path.isdir(src_dir):
        raise FileNotFoundError(f"Missing source dir: {src_dir}")
    count = 0
    for dirpath, _, filenames in os.walk(src_dir):
        for fn in sorted(filenames):
            check_safe(fn)
            src = os.path.join(dirpath, fn)
            rel = os.path.relpath(src, src_dir)
            dst = os.path.join(DRV_OUT, dst_rel, rel)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(src, dst)
            count += 1
    return count


def main():
    if os.path.exists(DRV_OUT):
        shutil.rmtree(DRV_OUT)
    os.makedirs(DRV_OUT, exist_ok=True)

    # 1. 11 INF drivers (exact whitelisted binaries + INFs)
    simple_infs = [
        ("tb710audio", "work/woa-audio/tb710audio/out", ["tb710audio.sys", "tb710audio.inf"]),
        ("tb710bt", "work/woa-bt/tb710bt/out", ["tb710bt.sys", "tb710bt.inf"]),
        ("tb710batt", "work/woa-drivers/tb710batt/out", ["tb710batt.sys", "tb710batt.inf"]),
        ("tb710cam", "work/woa-drivers/tb710cam/out", ["tb710cam.sys", "tb710cam.inf"]),
        ("tb710keys", "work/woa-drivers/tb710keys/out", ["tb710keys.sys", "tb710keys.inf"]),
        ("tb710lid", "work/woa-drivers/tb710lid/out", ["tb710lid.sys", "tb710lid.inf"]),
        ("tb710sensors", "work/woa-drivers/tb710sensors/out", ["tb710sensors.sys", "tb710sensors.inf"]),
        ("tb710touch", "work/woa-drivers/tb710touch/out", ["tb710touch.sys", "tb710touch.inf"]),
        ("tb710wcn", "work/woa-drivers/wcn7850/out/tb710wcn", ["tb710wcn.sys", "tb710wcn.inf"]),
    ]
    for name, src_dir, files in simple_infs:
        for fn in files:
            copy_one(os.path.join(src_dir, fn), os.path.join(name, fn))

    # 1b. WCN7850 generic BT firmware (STRICTLY excluding bd_addr.bin)
    bt_fw_files = [
        "hmtbtfw20.tlv",
        "hmtnv20.b10f",
        "hmtnv20.b112",
        "hmtnv20.b201",
        "hmtnv20.b202",
        "hmtnv20.bin",
        "hpbtfw21.tlv",
        "hpnv21g.bin",
    ]
    for fn in bt_fw_files:
        copy_one(os.path.join("work/woa-bt/fw", fn), os.path.join("tb710bt/fw", fn))

    # 1c. tb710sensors FastRPC SSC registry/config tree
    sns_count = copy_tree_clean("work/woa-drivers/tb710sensors/fs", "tb710sensors/fs")

    # 1d. qcwlanhmt8380 (patched WCN7850 Wi-Fi driver + firmware)
    qcwlan_count = copy_tree_clean("work/woa-drivers/wcn7850/out/qcwlan", "qcwlanhmt8380")

    # 1e. Adreno750 GPU (latest Dec 10 KMD from out/ + UMD/Vulkan/OpenGL + firmware)
    gpu_pkg_dir = os.path.join(ROOT, "work/woa-drivers/tb710gpu/pkg/driver")
    for fn in sorted(os.listdir(gpu_pkg_dir)):
        if fn == "Adreno750.sys":
            continue  # use latest Dec 10 build below
        copy_one(os.path.join("work/woa-drivers/tb710gpu/pkg/driver", fn), os.path.join("Adreno750/driver", fn))
    copy_one("work/woa-drivers/tb710gpu/out/Adreno750.sys", "Adreno750/driver/Adreno750.sys")
    # Sync INF DriverVer to 12/10/2026,1.0.6.0 to match live tablet Dec 10 Adreno750.sys
    gpu_inf_path = os.path.join(DRV_OUT, "Adreno750/driver/Adreno750.inf")
    with open(gpu_inf_path, "r", encoding="utf-8") as f:
        inf_txt = f.read()
    inf_txt = inf_txt.replace("DriverVer=12/07/2026,1.0.0.0", "DriverVer=12/10/2026,1.0.6.0")
    with open(gpu_inf_path, "w", encoding="utf-8", newline="\r\n") as f:
        f.write(inf_txt)
    gpu_fw_count = copy_tree_clean("work/woa-drivers/tb710gpu/pkg/firmware", "Adreno750/firmware")

    # 2. 3 non-INF components (clean binaries + public ONNX models only)
    copy_one("work/woa-drivers/tb710bl/out/tb710bl.sys", "tb710bl/tb710bl.sys")
    copy_one("work/woa-drivers/tb710cpu/out/tb710cpu.sys", "tb710cpu/tb710cpu.sys")
    copy_one("work/woa-drivers/tb710face/out/tb710face_svc.exe", "tb710face/tb710face_svc.exe")
    copy_one("work/woa-drivers/tb710face/out/tb710face_cp.dll", "tb710face/tb710face_cp.dll")
    copy_one("work/woa-drivers/tb710face/models/face_detection_yunet_2023mar.onnx", "tb710face/models/face_detection_yunet_2023mar.onnx")
    copy_one("work/woa-drivers/tb710face/models/face_recognition_sface_2021dec.onnx", "tb710face/models/face_recognition_sface_2021dec.onnx")

    # Final audit walk
    total_files = 0
    total_bytes = 0
    for dp, _, fns in os.walk(DRV_OUT):
        for fn in fns:
            check_safe(fn)
            p = os.path.join(dp, fn)
            total_files += 1
            total_bytes += os.path.getsize(p)

    print(f"OK: staged {total_files} files ({total_bytes / (1024 * 1024):.2f} MiB) into {DRV_OUT}")
    print(f"    sensors/fs={sns_count}, qcwlan={qcwlan_count}, gpu_fw={gpu_fw_count}, bt_fw={len(bt_fw_files)}")


if __name__ == "__main__":
    main()
