# Direct-Fastboot Packaging & Flashing Tools (`packaging/`)

Builds a self-contained pure-Fastboot Windows 11 ARM64 flash package from a
user-supplied Windows 11 ARM64 `install.wim`, compiled U-Boot (`boot_a.img`),
Mu-Silicium (`mu-p1-win11.bin`), and staged TB710FU drivers — **no WinPE and no
NBD required**.

## Layout

- `woa-pack/build_direct_release.py` — builds the full release package:
  `images/{boot_a.img, misc_zero.img, super_esp.img, win11_userdata.img}`,
  Windows/Linux pure-Fastboot flash scripts (`flash.bat`, `flash.sh`,
  `scripts/*.ps1`), `unattend.xml` (skip OOBE + auto-extend `C:` + install
  drivers on first boot), and `checksums.txt`.
- `woa-pack/build_direct_stage_a.py` — Stage-A sparse 4Kn FAT32 ESP + NTFS
  bootstrap image builder (`mkfs.ntfs`, `wimlib-imagex`, `img2simg`).
- `woa-pack/stage_drivers.py` — whitelist-only driver stager enforcing strict
  exclusion of personal/device-unique artifacts (`bd_addr.bin`, `persist.img`,
  `gallery.bin`, `*.obj`, `*.log`, camera dumps).
- `woa-pack/pack_uefi_bootimg.py` — AVB boot image helper.
- `woa-pack/finalize_package.py`, `apply_skip_oobe.py`, `resume_build.py` —
  packaging helpers.
- `direct-stage-a/flash_stage_a.sh` — Stage-A Fastboot flash script.
- `win11-stage-legacy/` — historical WinPE-stage batch/PowerShell/initrd scripts
  retained for reference.

> **Path note**: Update the top-level `ROOT` / `BOOT_SRC` / `WIM_PATH`
> constants in `woa-pack/*.py` to point to your local build outputs before
> running.

## Partition Safety

Only `misc`, `boot_a`, `super`, and `userdata` are written during pure-Fastboot
flashing. Always audit your tablet's GPT table beforehand with
[tools/gpt_audit.py](../tools/gpt_audit.py) and **never** touch `persist`,
`modemst*`, `fsg`, `fsc`, `devinfo`, `frp`, `keystore`, `ssd`, `secdata`,
`uefivarstore`, `cdt`, or `ddr`.
