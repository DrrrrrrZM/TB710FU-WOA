# TB710FU WoA 12GB 内存识别异常排查与动态探测修复报告

- **日期**：2026-12-10
- **设备**：Lenovo XiaoXin Pad Pro GT（`TB710FU`，高通 SM8650 / Lanai，12GB 硬件版本）
- **系统环境**：Windows 11 ARM64 Pro 26300（`<tablet-win11-ip>`）+ Arch Linux ARM 双启动（`<tablet-arch-ip>`，默认主启动项）
- **结论**：已完成**方案 B（动态 RAM 分区探测）**改造与实机验收。Windows 11 已完整识别 **12.00 GiB**（Samsung LPDDR5 @ 2739 MHz），可用物理内存由 `5.853 GiB` 提升至 **`11.038 GiB`**（净增 `+5,309 MiB`），并通过 **7 GiB** 高地址逐页读写校验，外设驱动零回归；未改动 `boot_a`、分区表及 Windows 驱动。

---

## 一、问题现象与根因定位

### 1. 现象
- 物理内存为 12GB，但 Windows 11 仅显示已安装 **7.00 GiB**（`Win32_PhysicalMemory.Capacity = 7,516,192,768 B`），实际可用物理内存仅 **`5,993.82 MiB`（`5.853 GiB`）**。
- SMBIOS DDR 厂商、类型与频率均缺失（`Not Specified` / `SMBIOSMemoryType = 2` / `0 MHz`）。

### 2. 四层边界排查结论
1. **硬件层（已确认 12GB 版本）**：U-Boot `bdinfo` 实测高地址 DRAM bank 为 `memory[9] 0x880000000+762 MiB`、`memory[10] 0x8B0000000+127 MiB`、`memory[11] 0x8C0000000-0xAFFFFFFFF (9,216 MiB)`；Arch Linux `/proc/iomem` 同样完整识别至 `0xAFFFFFFFF`。
2. **原厂固件层（XBL / TZ / HYP / U-Boot）**：无异常，12GB DDR 均已正常初始化。
3. **Windows 系统与驱动层**：`HKLM\BCD00000000\Objects` 无 `truncatememory (25000060)` / `removememory (25000061)` 限制；`Loader Reserved/.Raw` 仅 `842.26 MiB`，所有 `tb710*` 与高通驱动正常，无异常驱动占用内存。
4. **UEFI 移植补丁层（根因所在）**：
   - `Platforms/Lenovo/tb710fuPkg/Library/MemoryMapLib/MemoryMapLib.c` 在 `dbg77` 阶段为绕开 WinPE ramdisk `0xED` 蓝屏，将 `DRAM_High_4`（`0x980600000`）从 `0x152A00000`（5,418 MiB）临时截断为 `0x40000000`（1,024 MiB），导致 `0x9C0600000` 以上 **4,394 MiB** 未上报；Windows 内核 `Physical Memory/.Translated` 仅 21 段且止于 `0x9C0600000`，与静态表逐字节一致。
   - `tb710fu.fdf` 中 `RamManagerDxe` 被注释，`DXE.inc` / `APRIORI.inc` 中 `DDRInfoDxe` 被注释。
   - `SmBiosTableDxe`（`SmBiosTable.c:317-367`）直接汇总 `gBS->GetMemoryMap()` 全部 `AddMem`（`6,834.70 MiB = 6.675 GiB`）后按 `ALIGN_VALUE(..., SIZE_1GB)` 向上取整写入 SMBIOS Type 16/17/19，表现为“7GB”。

---

## 二、上游 GitHub 调研参考

- **`Project-Silicium/Mu-Silicium` PR#2112 & Commit `8a16f525`**：SM8650（`LanaiPkg` / OnePlus `giulia`）标准方案为静态 `MemoryMapLib.c` 仅声明低 4GB 保留区与 UEFI 内部区，由闭源 `EnvDxeEnhanced` 提供 `EFI_RAMPARTITION_PROTOCOL`、`DDRInfoDxe` 提供 DDR 元数据，再由 `SiliciumPkg/Drivers/RamManagerDxe` 动态映射全部剩余内存，天然兼容 8GB / 12GB / 16GB 多硬件版本。
- **同类静态修复参考**：PR#744（Lenovo Y700 12GB `MemoryMapLib.c` 扩展至 11.5GB）、PR#2197（peridot）、PR#2134（macan）、PR#2010（修复区间重叠）。
- **避坑案例**：ISSUE#2120（OnePlus `infiniti`）指出启用 `RamManagerDxe` 时若静态表漏标底层保留区，OS 首次写入会触发 `Synchronous External Abort (DFSC 0x10)`。因此本机改造前先对 `sm8650-lenovo-tb710fu.dtb` 全部 40 条 `reserved-memory` 及 `p1-memmap.log` 做了逐条覆盖审计。

---

## 三、方案 B 改动清单

所有改动均位于 `work/woa-mu/Mu-Silicium/Platforms/Lenovo/tb710fuPkg/`（原文件均留存 `*.bak-pre-rammgr-20261210` 备份）：

1. **`Library/MemoryMapLib/MemoryMapLib.c`**
   - 移除硬编码的 `DRAM_High_1..4`，交由 `RamManagerDxe` 按实机 XBL RAM 分区表动态探测（兼容 8GB 与 12GB 两种硬件版本）。
   - 保留 `P1DBG_Log`（`0x980000000`，128 KiB，`Reserv`），使 `RamManagerDxe` 自动跳过调试日志区。
   - 新增 `XBL_Reserved`（`0xD4E00000..0xD5100000`，3 MiB，`Reserv`），封堵 `DXE_Heap` 与 `Display_Reserved` 之间的 XBL 保留空洞（`p1-memmap.log` 确认 `0xD4E23000..0xD6A00000` 为保留区）。
   - `python3 work/woa-mu/check_memmap_overlaps.py` 校验通过：75 条记录，**0 overlaps**。
2. **`tb710fu.fdf`**
   - 启用 `INF SiliciumPkg/Drivers/RamManagerDxe/RamManagerDxe.inf`（位于 `SmBiosTableDxe` 之前；已验证 `Binaries/tb710fu/EnvDxeEnhanced/EnvDxeEnhanced.efi` 原生提供 `gEfiRamPartitionProtocolGuid`）。
3. **`Include/DXE.inc` & `Include/APRIORI.inc`**
   - 启用 `INF Binaries/tb710fu/DDRInfoDxe/DDRInfoDxe.inf`，为 `SmBiosTableDxe` 补全 LPDDR5 厂商、类型与频率信息。

---

## 四、构建、部署与一次性切入测试

- **构建命令**：`cd work/woa-mu/Mu-Silicium && .venv/bin/python build_uefi.py -d tb710fu -r DEBUG`
- **产物校验**：
  - 本地归档：`work/woa-mu/mu-p1-tb710fu-dbg106-rammgr.bin`（`4,194,416 B`）
  - `SHA256`：`04443008e1dfe9ee0f845d9d83974fc54ce664cea8a638b26d9b57ae6304ea05`
  - `CRC32`：`f31cc333`
  - `Guid.xref` 确认 `RamManagerDxe`、`DDRInfoDxe`、`EnvDxeEnhanced`、`SmBiosTableDxe` 均已打包进 `FVMAIN`。
- **平板部署（Arch Linux `<tablet-arch-ip>`）**：
  - 备份原镜像至 `/EFI/WOA/mu-p1-win11.bin.bak-20261210`（`SHA256: 769de92b67ac39ab91d8a56c83551660a13b946d05b61bbabf4457688faddc2c`）。
  - 部署新镜像至 `/EFI/WOA/mu-p1-win11.bin` 并留档 `/EFI/WOA/mu-p1-dbg106-rammgr.bin`，远端 SHA256 校验一致。
- **一次性切入 Windows 11**：
  - 实机 `boot_a`（`boot_uefi_dualboot-win11once-20261210.img`，`SHA256: 510d25465617104270c3f62ab17af4496a777657e0b8f57203076618ffb2f7de`）支持 `boot_win11_once`。
  - 在 `super`（`/dev/sda8`，FAT32）写入 `/BOOT_WIN11.ONCE` 后重启，U-Boot 在启动 Windows 前自动 `fatrm /BOOT_WIN11.ONCE`，29 秒进入 Windows 11；**主启动项未改动，下次重启自动默认回到 Arch Linux**。

---

## 五、实机验收结果（Windows 11 `<tablet-win11-ip>`）

| 检查项 | 修复前（静态截断） | 修复后（`dbg106-rammgr`） | 状态 |
|---|---|---|---|
| **SMBIOS Type 16/17 容量** | `7.00 GiB`（`7,516,192,768 B`） | **`12.00 GiB`**（`12,884,901,888 B`，`MaxCapacity = 12,582,912 KB`） | 通过 |
| **SMBIOS DDR 信息** | `Not Specified` / Type `2` / `0 MHz` | **Samsung** / **LPDDR5**（Type `35`）/ **`2739 MHz`** | 通过 |
| **Windows 可用物理内存** | `5,993.82 MiB`（`5.853 GiB`） | **`11,302.87 MiB`（`11.038 GiB`）** | 净增 `+5,309.05 MiB` |
| **`Physical Memory/.Translated`** | 21 段，止于 `0x9C0600000` | 28 段，最高 `[27] 0x980020000..0xB00000000`（`6,143.88 MiB`） | 通过（自动绕开 `P1DBG_Log`） |
| **`Loader Reserved/.Raw`** | 28 段，`842.26 MiB` | 32 段，`845.26 MiB`（含 `XBL_Reserved` `0xD4E00000..0xD5100000`） | 通过 |
| **高地址内存压测** | — | 分配并逐页读写校验 **7 GiB**（`28 × 256 MiB`，空闲 `9,103.76 MiB → 1,938.02 MiB`），`MEM_STRESS_7GIB_OK=True` | 通过 |
| **外设驱动回归** | 全部 `OK` | `Adreno750`、`qcwlan`、`tb710audio`、`tb710batt`（`84% / 4117 mV / BatteryStatus=2`）、`tb710bt`、`BthMini`、`BTHPORT`、`tb710cam`、`tb710cpu`、`tb710touch`、`tb710wcn` 全部 `Running / OK` | 无回归 |

---

## 六、备份与回滚方法

- **平板固件回滚（Arch Linux 侧执行）**：
  ```bash
  sudo cp /EFI/WOA/mu-p1-win11.bin.bak-20261210 /EFI/WOA/mu-p1-win11.bin && sync
  ```
  （另保留 golden 基准 `/EFI/WOA/mu-p1-golden-dbg101-quiet.bin`，`SHA256: 14f183f0...`）
- **本地源码回滚**：将 `Platforms/Lenovo/tb710fuPkg/` 下 4 个 `*.bak-pre-rammgr-20261210` 文件覆盖回原路径即可。
- **未改动项**：`boot_a`、LUN1–4 分区表、Windows 系统盘与所有 Windows 驱动均未修改。
