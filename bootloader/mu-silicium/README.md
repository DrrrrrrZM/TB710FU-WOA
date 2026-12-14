# Project-Silicium / Mu UEFI for Lenovo TB710FU (SM8650)

Provides the `Platforms/Lenovo/tb710fuPkg` board package, ACPI tables
(`DSDT`, `APIC`, `FACP`, `GTDT`, `MCFG`, `PPTT`), `Tb710KeysDxe`, dynamic 8/12 GB
RAM partition probing, SMBIOS Type 4 (1 socket) & Type 17 (8448 MT/s) fixes,
`Ext4Pkg`, and patches for `Mu-Silicium`, `Mu_Basecore`, and `Common/Mu`.

## Upstream Baselines

| Repository | Commit | Patch |
| --- | --- | --- |
| `Project-Silicium/Mu-Silicium` | `30cadfb43a8c` | `patches/0001-mu-silicium-tb710fu.patch` |
| `microsoft/mu_basecore` (`Mu_Basecore/`) | `c96049e13532` | `patches/0002-mu-basecore-tb710fu.patch` |
| `microsoft/mu_plus` (`Common/Mu/`) | `b85fb3793c7a` | `patches/0003-common-mu-tb710fu.patch` |

## Apply & Build

```bash
git clone https://github.com/Project-Silicium/Mu-Silicium.git src/Mu-Silicium
git -C src/Mu-Silicium checkout 30cadfb43a8c
git -C src/Mu-Silicium submodule update --init --recursive

git -C src/Mu-Silicium apply ../../patches/0001-mu-silicium-tb710fu.patch
git -C src/Mu-Silicium/Mu_Basecore apply ../../../patches/0002-mu-basecore-tb710fu.patch
git -C src/Mu-Silicium/Common/Mu apply ../../../patches/0003-common-mu-tb710fu.patch

cp -a overlay/Platforms overlay/Resources overlay/Features src/Mu-Silicium/
cp -a overlay/Mu_Basecore/ShellPkg/Application/Shell/Tb710BringUp.h \
      src/Mu-Silicium/Mu_Basecore/ShellPkg/Application/Shell/

# Recompile DSDT/PPTT if modified:
#   iasl src/Mu-Silicium/Platforms/Lenovo/tb710fuPkg/AcpiTables/DSDT.dsl
#   iasl src/Mu-Silicium/Platforms/Lenovo/tb710fuPkg/AcpiTables/PPTT.dsl

# Build via Project-Silicium's build_uefi.sh:
cd src/Mu-Silicium && ./build_uefi.sh -d tb710fu -r RELEASE
```

The resulting `Build/tb710fuPkg/RELEASE_CLANGPDB/FV/SILICIUM_UEFI.fd-bootshim`
is deployed to the FAT32 ESP (`super`) as `/EFI/WOA/mu-p1-win11.bin`.

## Helper Tools (`tools/`)

- `check_memmap_overlaps.py` — validates UEFI memory map regions for overlaps
- `uboot_cmd.py` / `uboot_bridge.py` / `ymodem_send.py` — USB ACM U-Boot serial & YMODEM transfer helpers
- `dump_dxe_text.py` / `parse_md_b.py` / `read_p1dbg_log.py` — early DXE RAM log decoders
