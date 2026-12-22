# T5 Pogo power: baseline U-Boot + appended T5 DTB (`regulator-boot-on`)

The Pogo keyboard cover needs two PM8550B rails before the Windows
`tb710pogo.sys` driver can talk to it over UART:

| Regulator | PM8550B node | DTB rail | Setpoint | Mode |
| --- | --- | --- | --- | --- |
| LDO1B | `ldo1` | `vreg_l1b_1p8` | 1.800 V | HPM |
| LDO8B | `ldo8` | `vreg_l8b_1p8` | 3.296 V | HPM |

These are the same rails voted by the Linux `lenovo_keyboard` driver. The
Windows driver itself does not write RPMh or SPMI; the power handoff is done
by the T5 `boot_a` image.

## Source change

`bootloader/uboot/overlay/arch/arm/dts/sm8650-lenovo-tb710fu-u-boot.dtsi`
adds the two regulator nodes and `regulator-boot-on;` on each. U-Boot's
existing regulator uclass marks the devices for probe-after-bind, and
`regulator_autoset()` applies the DTB min/max voltage and HPM mode.
RPMh resource addresses are resolved from the AOP command DB
(`ldo1b` / `ldo8b`); no PMIC address is hard-coded in the driver.

The tested candidate was built with the **baseline U-Boot binary code left
byte-for-byte intact** and only its appended DTB replaced:

| Item | Value |
| --- | --- |
| Baseline U-Boot code before DTB | 1,386,656 B, SHA256 `43d989af52d3bd98b350578ea9c110d9547c091dcd0637ebac753dc76bac25a2` |
| New appended DTB | 160,504 B, SHA256 `7d7de6a5a321e149a4741918e7b1d59a2ca2558c0a196266f6cd1657b47971a0` |
| Composed U-Boot payload (code + DTB) | 1,547,160 B, SHA256 `9056cc6d98884d8692071a93379d45b94537d4933d5eaa23ec2f33dfe62fcfa1` |
| Packed boot v4 `boot_a` candidate | 100,663,296 B, SHA256 `15e97594cd345797ae9cf2e215f3fdf2a5febd8490cebbffa9b38a6137ba0f28` |

The candidate's U-Boot code hash is the stock baseline code hash: no rebuilt
U-Boot binary was substituted. Only the appended DTB was regenerated and the
boot v4 header/AVB footer repacked with the project's normal packer. The
resulting image is a hardware test artifact and is not stored in the git
repository; the checked-in overlay DTSI is the source for the appended DTB.

## On-device verification

On the TB710FU test unit, the baseline-U-Boot + T5 boot-on DTB candidate
successfully started U-Boot and continued into Windows. Entering the U-Boot
maintenance console and querying both rails gave:

```text
=> regulator dev vreg_l1b_1p8
dev: vreg_l1b_1p8 @ ldob1
=> regulator status
Regulator vreg_l1b_1p8 status:
 * enable:         1 (true)
 * value uV:       1800000
 * current uA:      (err: -38)
 * mode id:         3 (PMIC5_LDO_MODE_HPM)
=> regulator dev vreg_l8b_1p8
dev: vreg_l8b_1p8 @ ldob8
=> regulator status
Regulator vreg_l8b_1p8 status:
 * enable:         1 (true)
 * value uV:       3296000
 * current uA:      (err: -38)
 * mode id:         3 (PMIC5_LDO_MODE_HPM)
```

`current uA` returning `-38` (`-ENOSYS`) means this RPMh regulator driver does
not implement current readback; it does not indicate a power failure.

## Rollback and limits

- These results are from the contributor's TB710FU and that tested candidate.
  They are not a guarantee for another board, firmware version or rebuild.
- Keep a verified stock `boot_a.img` backup and restore it if a candidate
  fails to boot. The earlier rebuilt-U-Boot candidates that replaced the code
  were not bootable; do not assume a freshly compiled U-Boot has the same
  behavior as the baseline binary.
- The driver still needs the Windows-facing `tb710pogo.sys` protocol support;
  the U-Boot change only leaves LDO1B/LDO8B enabled at its handoff.
