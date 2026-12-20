# Native ARM64 UEFI U-Boot for TB710FU (WOA)

Chainloads Project-Silicium / Mu UEFI from `super:/EFI/WOA/mu-p1-win11.bin`
and runs `woa_prep` on every boot to idempotently:
- fix `super` (ESP) and `userdata` (Basic Data) GPT partition types,
- patch the current tablet's Disk/ESP/Userdata GUIDs into `EFI\Microsoft\Boot\BCD`, and
- refresh Qualcomm A/B slot success/retry attributes on LUN4 (`sde`) so repeated
  Windows reboots never fall back to Fastboot.

Hold **Volume Down** during boot to enter the maintenance menu (USB ACM console,
Fastboot, EDL 9008, shell, reset, poweroff).

## Layout

| Path | Description |
| --- | --- |
| `configs/tb710fu.fragment` | Kconfig fragment merged onto `qcom_defconfig` |
| `patches/0001-tb710fu-woa-uboot.patch` | Board/driver/EFI patch against U-Boot `v2026.10` (`5508406582f6`) |
| `overlay/` | Board DTS/dtsi, `tb710fu.env`, `woa_prep.c`, `aml.c`, `edl.c`, `phy-pm8550b-eusb2.c`, `noto_cjk_menu.ttf` |
| `scripts/build.sh` | Clang/LLD build script (update `ROOT` / `BASE_BOOT_IMG` paths before running) |
| `scripts/pack_uboot_bootimg.py` | Packs `u-boot.bin` into an AVB v4 `boot_a.img` using your stock `boot_a.img` header |

## Build

```bash
git clone --depth 1 --branch v2026.10 https://source.denx.de/u-boot/u-boot.git src/u-boot
git -C src/u-boot apply ../../patches/0001-tb710fu-woa-uboot.patch
cp -a overlay/. src/u-boot/
make -C src/u-boot ARCH=arm CROSS_COMPILE=aarch64-linux-gnu- qcom_defconfig
./src/u-boot/scripts/kconfig/merge_config.sh -m -O src/u-boot src/u-boot/.config configs/tb710fu.fragment
make -C src/u-boot ARCH=arm CROSS_COMPILE=aarch64-linux-gnu- olddefconfig
# Adjust paths in scripts/build.sh, then run:
./scripts/build.sh
```

## TB710FU Pogo keyboard power DTB

`overlay/arch/arm/dts/sm8650-lenovo-tb710fu-u-boot.dtsi` also describes the
two PM8550B rails used by the Pogo keyboard cover: LDO1B (`vreg_l1b_1p8`,
1.800 V) and LDO8B (`vreg_l8b_1p8`, 3.296 V), both with
`regulator-boot-on;`. They are enabled by U-Boot's regulator uclass so Windows
does not need a PMIC driver for the accessory. The TB710FU hardware test used
the intact baseline U-Boot code with only its appended DTB replaced by the DTB
built from this overlay; U-Boot reported both rails enabled at the expected
voltages in HPM mode. See `drivers/tb710pogo/T5_POWER.md` for the hashes,
readback evidence and rollback notes.
