<p align="right"><b>English</b> · <a href="README.zh-CN.md">简体中文</a></p>

# Windows 11 on ARM for the Lenovo Xiaoxin Pad Pro GT (TB710FU)

Source code, bootloader patches, custom Windows 11 ARM64 drivers, incremental
hotfix scripts, and direct-Fastboot packaging tools for running **Windows 11
ARM64** on the **Lenovo Xiaoxin Pad Pro GT** (`TB710FU` / Snapdragon 8 Gen 3 /
SM8650).

**Supported hardware**: Lenovo TB710FU (SM8650, unlocked bootloader, tested on
12 GB + 256 GB with ZUXOS 1.5.04.495 base firmware; dynamic RAM probing and
automatic C: partition expansion support 8/12 GB RAM and 128/256/512 GB UFS).
**Do not flash on any other device.**

> **Project status**: Development is archived/paused for community reuse and
> reference. Companion Linux port:
> [TB710FU-Archlinux](https://github.com/deinthoedoka/TB710FU-Archlinux).

---

## Hardware Support Status

| Subsystem | Status | Driver / Component & Notes |
| --- | --- | --- |
| Built-in Display 3200×2000 | ✅ | Dual DSI + DSC (`Adreno750.sys`), **5 refresh rates (30 / 60 / 90 / 120 / 144 Hz)**, 12-bit smooth dimming (`DispBrightThread`), dual SY7758 backlight (`tb710bl.sys`) |
| GPU (Adreno 750) | ✅ | `Adreno750.sys` WDDM KMD (231–903 MHz proportional scheduler, TouchBoost) + Mesa 27 Turnip Vulkan 1.4 / Zink OpenGL 4.6 / DXVK D3D11 / VKD3D D3D12 + Task Manager GPU utilization (`drivers/mesa-wddm/`) |
| Video VPU (Iris VPU 3.3) | ✅ | `QcomIris.sys` SM8650 VideoCC + VPU 3.3 KMD (`drivers/tb710iris/`) + Media Foundation MFT (global H.264 / HEVC / VP9 / AV1 hardware decode) |
| Touch & Active Stylus | ✅ | `tb710touch.sys` (Novatek NT36532, 120/144 Hz sync, AC/DC charging anti-noise mode, TouchBoost trigger) |
| Speakers & Dual Microphones | ✅ | `tb710audio.sys` (PortCls WaveRT + Topology: 4× AW88461 TDM speakers + WCD9395 SoundWire dual microphones, simultaneous playback/capture) |
| Wi-Fi 7 (WCN7850) | ✅ | `tb710wcn.sys` (GICv3-MBI PCIe interrupt bridge) + patched `qcwlanhmt8380` + disconnect/power-save stability fix |
| Bluetooth (WCN7850) | ✅ | `tb710bt.sys` (GENI UART14 @ 3.2 Mbaud, async background FW load, Classic + BLE + A2DP; SCO/HFP voice calls unsupported) |
| Triple Cameras | ✅ | `tb710cam.sys` (AVStream + software ISP: Rear OV13B10 + GT9772B AF, Front GC13A2, Macro GC02M1) |
| Offline Face Unlock | ✅ | `tb710face` (Credential Provider DLL + LocalSystem service backed by OpenCV Zoo YuNet / SFace ONNX models) |
| Sensors & Auto-Rotation | ✅ | `tb710sensors.sys` (ADSP FastRPC SSC HID: ambient light + Windows auto-brightness, 3D accelerometer + auto-rotate, 3D gyrometer) |
| Flip-Cover Hall Sensor | ✅ | `tb710lid.sys` (TLMM GPIO66 native Windows lid switch `GUID_DEVICE_SYS_BUTTON` / `LIDACTION`) |
| Battery, Charging & USB-C Host | ✅ | `tb710batt.sys` (sole ADSP GLINK 4-channel hub: PMIC battery, audio GPR, IPCRTR IMU, FastRPC + PM8550B eUSB2 repeater USB Host fix) |
| CPU / L3 / DDR Scaling & Thermals | ✅ | `tb710pep.sys` (native Windows FxPPM PEP across 4 EPSS CPU domains + L3 + TSENS thermal loop + TouchBoost) + `tb710boost.exe` foreground-switch helper; Mu UEFI SMBIOS 8448 MT/s & 1-socket PPTT |
| Power / Volume Keys & S0ix | ✅ | `tb710keys.sys` (SPMI Observer dual-instance HID + phantom-key fix + GSIV 513 wake IRQ; Modern Standby enter/wake verified; long-term DRIPS power draw not fully benchmarked) |
| RAM (8 GB / 12 GB) | ✅ | Mu-Silicium dynamic RAM partition probing (full 12 GB usable RAM verified) |
| Original Pogo Keyboard + Touchpad | ⚠️ Experimental (AI-generated) | `tb710pogo.sys` — root-enumerated KMDF + VHF over QUP1 SE7 UART: original Pogo keyboard and 4-contact Precision Touchpad. **AI-generated code; independent review needed.** Known touchpad click/two-finger-tap latency (~200 ms) remains under investigation. |
| External USB-C DisplayPort | ❌ | Not enabled in Windows KMD |
| Fingerprint / Cellular / GPS | ❌ | No Windows driver (fingerprint); Wi-Fi-only tablet (no modem) |

---

## Boot Chain & Direct-Fastboot Architecture

No WinPE and no NBD are required for deployment:

```text
Stock ABL (Fastboot / unlocked bootloader)
  └─ boot_a: Native ARM64 UEFI U-Boot (v2026.10 + woa_prep)
       ├─ Auto-fixes super (ESP) / userdata (Basic Data) GPT types
       ├─ Auto-patches current tablet Disk/Partition GUIDs into BCD
       ├─ Auto-refreshes Qualcomm A/B slot success/retry counters
       └─ fatload super:/EFI/WOA/mu-p1-win11.bin
            └─ Project-Silicium / Mu UEFI (Platforms/Lenovo/tb710fuPkg)
                 ├─ Dynamic 8/12 GB RAM probing, SMBIOS Type 4/17 (8448 MT/s)
                 ├─ ACPI DSDT / APIC / FACP / GTDT / MCFG / PPTT
                 └─ EFI\Microsoft\Boot\bootmgfw.efi → Windows 11 ARM64 (userdata NTFS)
```

Hold **Volume Down** at boot to enter the U-Boot maintenance menu (USB ACM
serial console, Fastboot, EDL 9008, U-Boot shell).

---

## Repository Layout

```text
bootloader/
  uboot/          Native ARM64 UEFI U-Boot patch (v2026.10), board DTS/env, woa_prep.c, AVB packer
  mu-silicium/    Mu-Silicium / Mu_Basecore / Common/Mu patches, Platforms/Lenovo/tb710fuPkg, ACPI, Ext4Pkg, tools
  acpi-tools/     Early ACPI table generation & UEFI memory map audit scripts
drivers/
  wdk-defs/       Text .def export definitions + llvm-dlltool generator (no Microsoft binaries)
  tb710gpu/       Adreno 750 WDDM KMD (AGPL-3.0), refresh-rate/dimming/scheduler fixes & host tests
  mesa-wddm/      Mesa 27.0 Freedreno/Turnip WDDM GPU utilization patch & ARM64X/x86 cross-build configs
  tb710iris/      SM8650 Iris VPU 3.3 video decode/encode KMD overlay (AGPL-3.0) & host tests
  tb710audio/     4× AW88461 speaker + WCD9395 dual mic PortCls driver & ACF register generator
  tb710batt/      ADSP GLINK 4-channel hub (PMIC / audio GPR / IPCRTR IMU / FastRPC) & USB-C host fix
  tb710bt/        WCN7850 GENI UART14 3.2 Mbaud Bluetooth BTHX filter driver (async FW download)
  tb710wcn/       WCN7850 GICv3-MBI PCIe Wi-Fi interrupt bridge & qcwlanhmt8380 patcher
  tb710touch/     Novatek NT36532 touch/stylus HID minidriver + gen_nvt_fw_blob.py
  tb710pogo/      Original Pogo keyboard + 4-contact Precision Touchpad (root KMDF/VHF; experimental, AI-generated)
  tb710sensors/   ADSP FastRPC SSC HID sensors (ALS, 3D Accel, 3D Gyro) & PowerShell diagnostic tools
  tb710cam/       SM8650 CAMSS AVStream triple-camera driver & software ISP
  tb710face/      Offline face unlock Credential Provider & LocalSystem service
  tb710pep/       Native Windows FxPPM PEP CPU/L3/TSENS driver + tb710boost.exe helper & host tests
  tb710cpu/       Legacy CPU/L3/RPMh DDR frequency driver (reference)
  tb710bl/        Dual SY7758 backlight driver
  tb710keys/      SPMI Observer hardware power/volume keys HID driver + S0ix wake IRQ
  tb710lid/       Flip-cover hall sensor (GPIO66) native Windows lid switch driver
  tb710gpuprobe/  GPU MMIO/SMMU bring-up probe driver
  pep-toolchain/  Clang-cl cross-build shim for QualcommPEP research
  win-ssh/        Optional Windows OpenSSH setup script (sanitized)
patches/          11 incremental Windows-side hotfix scripts & READMEs (scripts/configs only)
packaging/        Pure Fastboot Windows 11 ARM64 image builder & flash scripts
tools/            gpt_audit.py UFS GPT partition safety auditor
docs/             Sanitized architecture notes, bugcheck postmortems, and bring-up reports
```

See [bootloader/uboot/README.md](bootloader/uboot/README.md),
[bootloader/mu-silicium/README.md](bootloader/mu-silicium/README.md),
[drivers/README.md](drivers/README.md), [patches/README.md](patches/README.md),
and [packaging/README.md](packaging/README.md) for component-level build and usage instructions.

---

## Quick Start (Build from Source)

1. **Prerequisites**: Unlocked TB710FU bootloader, full offline EDL backup, Linux x86_64 host with `clang`/`lld-link`/`llvm-dlltool`, Python 3, `iasl`, and a local Windows 11 ARM64 ISO/WIM + WDK 26100 headers (for KMDF/AVStream/WDDM drivers).
2. **Build U-Boot (`boot_a.img`)**: Follow [bootloader/uboot/README.md](bootloader/uboot/README.md) using your own stock `boot_a.img` as the AVB header template.
3. **Build Mu-Silicium (`mu-p1-win11.bin`)**: Follow [bootloader/mu-silicium/README.md](bootloader/mu-silicium/README.md) to patch `Mu-Silicium` + submodules and build `tb710fuPkg`.
4. **Build Drivers**: Generate import stubs via `drivers/wdk-defs/gen_libs.sh`, prepare your device-extracted firmware (see [drivers/README.md](drivers/README.md)), and run each driver's `build.sh`.
5. **Package & Flash**: Follow [packaging/README.md](packaging/README.md) to build `super_esp.img` + `win11_userdata.img` from your Windows 11 ARM64 `install.wim` and flash via pure Fastboot. Test-signing (`testsigning on`) is required for self-signed drivers.

---

## What is NOT in This Repository

To keep this repository lightweight, clean, and compliant, the following are excluded:

- Windows 11 ARM64 ISO / `install.wim` / `install*.swm`, WinPE images, and raw/sparse `.img` flash images
- Prebuilt binaries: `mu-p1-*.bin`, `boot_*.img`, `.sys`, `.dll`, `.exe`, `.obj`, `.lib`, `.cat`, `.cab`, `.zip`, `.7z`
- Proprietary vendor firmware blobs (`novatek_nt36532_fw.bin` / `nvt_fw_blob.h`, `vpu33_4v.mbn`, `gen70900_*`, `gmu_gen70900.bin`, `qcwlanhmt8380` / `bdwlan*` / `wlanfw20.mbn`, `hmtbtfw20.tlv` / `hmtnv20.*`, `bd_addr.bin`, device-extracted `sensors/fs/`)
- Microsoft WDK 26100 SDK, `llvm-mingw` toolchains, Windows system DLL/SYS files, and ONNX models (download from OpenCV Zoo)
- Personal device data: `persist.img`, GPT backups, crash dumps (`.dmp`), camera test photos, SSH keys, and local credentials

---

## Credits & License

See [CREDITS.md](CREDITS.md) for upstream projects and firmware extraction rules.
Project scripts, docs, and original TB710FU drivers are MIT-licensed ([LICENSE](LICENSE));
`bootloader/uboot/` follows GPL-2.0+; `bootloader/mu-silicium/` follows BSD-2-Clause-Patent;
`drivers/tb710gpu/`, `drivers/tb710iris/`, `drivers/mesa-wddm/`, and `drivers/tb710audio/tb710mic_hw.c` follow GNU AGPL-3.0.

## Disclaimer

Flashing is risky and comes with no warranty. **Never** erase or overwrite
`persist`, `modemst1`, `modemst2`, `fsg`, `fsc`, `devinfo`, `frp`, `keystore`,
`ssd`, `secdata`, `uefivarstore`, `cdt`, or `ddr`, and never restore an old raw
Android `userdata` image (QTEE anti-rollback). Always keep a verified offline
EDL backup before modifying partitions.
