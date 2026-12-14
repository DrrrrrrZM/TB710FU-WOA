# Incremental Windows Hotfix Scripts (`patches/`)

These 11 numbered directories preserve the Windows-side installer/rollback
scripts (`.bat` / `.ps1`), Firefox AutoConfig tweaks, and release notes
(`README.txt`) corresponding to the post-release cumulative fixes for the
2026-12-12 direct-Fastboot Windows 11 ARM64 image.

**Compiled binaries (`.sys`, `.dll`, `.exe`, `mu-p1-win11.bin`, `.mbn`) are NOT
stored in git.** Build the corresponding drivers from `drivers/` and UEFI image
from `bootloader/mu-silicium/`, then place the built files alongside each
patch's scripts before running.

| # | Directory | Summary | Components Built From |
| --- | --- | --- | --- |
| 01 | `01-usb-host-fix/` | Fix PM8550B eUSB2 repeater clearing UEFI USB Host mode (USB keyboard/mouse/Hub) | `drivers/tb710batt` |
| 02 | `02-volume-keys-fix/` | Fix concurrent SPMI Observer phantom volume-up key presses | `drivers/tb710keys` |
| 03 | `03-ddr-speed-fix/` | Fix SMBIOS Type 17 MT/s display (8448 MT/s) & RPMh MC0/SH0 DDR scaling | `bootloader/mu-silicium`, `drivers/tb710cpu` |
| 04 | `04-wifi-disconnect-fix/` | Disable aggressive WCN7850 S0Idle/D3Cold/ASPM & improve MBI polling | `drivers/tb710wcn` |
| 05 | `05-gpu-touch-iris-hwdec/` | Ring-0 DWM GPU scheduling, 120 Hz touch sync, Firefox shader fix, QcomIris VPU 3.3 global hwdec | `drivers/tb710gpu`, `drivers/tb710touch`, `drivers/tb710iris` |
| 06 | `06-bt-boot-speed-fix/` | Async WCN7850 BT FW download (cuts boot PnP block from ~23.5s → ~2.0s) | `drivers/tb710bt` |
| 07 | `07-refresh-30-144hz/` | Enable 5-step constant-bitclk refresh rates (30 / 60 / 90 / 120 / 144 Hz) | `drivers/tb710gpu` |
| 08 | `08-autobrightness-smooth-dimming/` | Fix 1-based HID sensor enum for Windows auto-brightness + 12-bit smooth dimming | `drivers/tb710sensors`, `drivers/tb710gpu` |
| 09 | `09-touch-charging-fix/` | Add NT36532 AC/DC charging anti-noise command & protocol-frame filtering | `drivers/tb710touch` |
| 10 | `10-native-pep-gpu-util/` | Native Windows FxPPM PEP (`tb710pep`), 1-socket PPTT/SMBIOS UEFI, Mesa 27 GPU util reporting | `bootloader/mu-silicium`, `drivers/tb710pep`, `drivers/tb710gpu`, `drivers/mesa-wddm` |
| 11 | `11-cpu-gpu-sched-boost/` | Hetero-scale PEP v1.2.1 + prop45 GPU scheduler + TouchBoost + `tb710boost.exe` foreground boost | `drivers/tb710pep`, `drivers/tb710touch`, `drivers/tb710gpu` |
