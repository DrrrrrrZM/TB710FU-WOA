# Stage 1 调研报告：WinPE 下 USB Host 控制器打通方案

> 生成：2026-12-03 20:40 (GMT+8)
> 性质：**纯只读调研**，未改任何固件代码、未碰设备写操作、未向任何 ACPI 表暴露 UFS0。
> 目标：不动内部 UFS，让绿联 VL817 Hub + USB 键盘 `0603:9800` 在 WinPE 下亮灯可用。

---

## 一、Arch 运行时 USB 硬件参数（从平板 live DTB 反编译提取）

来源：`<arch-host>:/boot/sm8650-lenovo-tb710fu.dtb` → scp 到本地 → `dtc -I dtb -O dts`（平板无 dtc）。

### 1.1 xHCI 控制器 `usb@a600000`（qcom,sm8650-dwc3 wrapper）

| 项 | 值 | 备注 |
|---|---|---|
| 兼容串 | `qcom,sm8650-dwc3`, `qcom,snps-dwc3` | DWC3 控制器，内含 xHCI |
| MMIO 基址 | `0x00000000a600000` | `reg = <0x00 0xa600000 0x00 0xfc100>` |
| MMIO 长度 | `0xfc100` = 1,032,960 B (≈1008 KiB) | **xHCI 寄存器窗口**；注意 MemoryMapLib 里登记的是 `0x200000`（2 MiB，取整） |
| 时钟 | cfg_noc/core/iface/sleep/mock_utmi/xo | `assigned-clocks` = 192 MHz / 200 MHz |
| 复位 | GCC reset `<0x4e 0x1a>` | |
| DMA | `dma-coherent` + `iommus = <SMMU 0x40 0>` | SMMU-500 (phandle 0x4d @ 0x15000000)，**Stream ID = 0x40 = 64** |
| 电源域 | `<0x4e 0x06>` | GCC 电源域 |
| 角色 | `usb-role-switch` + 2 个 port | Type-C 双角色 |

### 1.2 中断（关键，ACPI 需要精确 GSIV）

`interrupts-extended` 6 个，前 3 个走 GIC，后 3 个走 PDC：

| 名字 | 控制器 | 原始值 | **ACPI GSIV** | 说明 |
|---|---|---|---|---|
| dwc_usb3 | GICv3 SPI | 133 (0x85) | **165** (133+32) | 主 xHCI 中断 |
| pwr_event | GICv3 SPI | 130 (0x82) | **162** | 电源事件 |
| hs_phy_irq | GICv3 SPI | 131 (0x83) | **163** | HS PHY |
| dp_hs_phy_irq | PDC 0xc2 | 14 (0x0e) | wakeup only | 需 PDC 处理，ACPI 可省略 |
| dm_hs_phy_irq | PDC 0xc2 | 15 (0x0f) | wakeup only | |
| ss_phy_irq | PDC 0xc2 | 17 (0x11) | wakeup only | |

GICv3 定义：`interrupt-controller@17100000`，`#interrupt-cells = <4>`。SPI→GSIV 换算 = SPI + 32。

### 1.3 PHY / Type-C / VBUS 供电链路（这一节决定方案成败）

```
USB-C 口 (connector@0, power-role=dual, data-role=dual)
  ├─ orientation-gpio = TLMM 29 (pmic-glink)
  ├─ CC/SBU 通信 → PMIC (pmic-glink UCSI) → 决定了 VBUS 5V 与角色切换
  ├─ SBU mux → WCD9395 USBSS typec-mux (i2c @0xe, mode/orientation-switch, reset=TLMM 152)
  ├─ HS 数据 → eUSB2 PHY @88e3000 → PM8550B eUSB2 repeater
  └─ SS 数据 → QMP USB3/DP PHY @88e8000 (mode/orientation-switch)
                  ↑ clocks/resets/power-domains 全靠 GCC + PMIC regulator
```

**DTS 源码里的决定性注释**（`sm8650-lenovo-tb710fu.dts:1241-1246`）：
```
/* DRD: pmic-glink UCSI flips dwc3 between device (NCM console) and
 * host (USB-C hub with keyboard/mouse).  Without this property dwc3
 * falls back to peripheral-only ("dr_mode forced to gadget"). */
usb-role-switch;
```
翻译：这块板的 USB-C 口**默认是 gadget（NCM 串口控制台）**，靠 AP 侧 pmic-glink UCSI 驱动翻成 host 才能接 hub/键盘。VBUS 5V 由 PMIC 经 UCSI 协商供给。

**这正是当前现象的根因深化**：Arch 下 UCSI 驱动把口翻成 host → 键盘亮灯；WinPE 下 Mu 固件没跑 UCSI/PMIC USB 栈 → 口停在 gadget、VBUS 未供给 → 键盘灯都不亮。**这比"ACPI 缺节点"更深一层——即使补了 ACPI 节点，没有 host 切换与 VBUS，Windows 枚举不到任何设备。**

---

## 二、Mu 固件现状审计

### 2.1 ACPI 发布机制（静态 AML，不动态生成）

- `tb710fu.fdf:63-68`：`FILE FREEFORM = PCD(PcdAcpiTableStorageFile)` 下 4 个 `SECTION RAW`：FACP / APIC / GTDT / **DSDT.aml**。
- `Mu_Basecore/.../AcpiPlatformDxe/AcpiPlatform.c:86-93,198-224`：启动时 `ReadSection(EFI_SECTION_RAW, PcdAcpiTableStorageFile)` → `InstallAcpiTable()`，即**直接安装静态 AML**，没有运行时表生成逻辑。
- `AcpiTables/` 只有 4 个 AML，**无 SSDT、无 IORT 表**。
- **DSDT.aml 反编译铁证**：整个表 236 字节，只有 7 个 `ACPI0007` CPU 设备（CPU0/3/4/5/6/7），**零 USB、零 UFS、零 IORT 设备描述**。Windows 从这张表看不到 xHCI，inbox `usbxhci.sys` 无加载机会。

### 2.2 USB 驱动：二进制齐全，但 tb710fu 构建一个都没启用

`Binaries/tb710fu/` 已有**现成闭源驱动**（.efi + .inf + .depex）：

| 驱动 | 用途 |
|---|---|
| `XhciDxe` + `XhciPciEmulation` | xHCI Host 控制器驱动 + PCI 模拟 |
| `UsbConfigDxe` / `UsbInitDxe` / `UsbPwrCtrlDxe` | USB 配置/初始化/供电控制 |
| `UsbBusDxe` / `UsbKbDxe` / `UsbMassStorageDxe` | USB 总线/键盘/大容量存储 |
| `UsbfnDwc3Dxe` / `UsbDeviceDxe` / `UsbMsdDxe` | Device 模式栈（当前 console 用） |
| `PmicGlinkDxe` | PMIC-glink 通信（UCSI  Potential） |
| `PmicDxe` / `ClockDxe` / `SmemDxe` / `DALTLMM` | PMIC/时钟/内存/ GPIO |

但 `Platforms/Lenovo/tb710fuPkg/Include/DXE.inc` 实际只启用了：`ClockDxe`(L61)、`SmemDxe`(L65)、`DALTLMM`(L39，注释"UFS GPIO/reset")、`SimpleTextInOutSerial`(L72)；**全部 USB 驱动未进构建**。
`PmicDxe` 被显式注释禁用（L40-42：`PmicDxe triggers Synchronous External Abort on SPMI 0x0C77C008`）。

**可复用模板**：`Platforms/Lenovo/j706fPkg/Include/DXE.inc:69-87` 有完整的 USB Host 栈加载顺序（PmicDxe→UsbPwrCtrlDxe→UsbfnDwc3Dxe→UsbBusDxe→UsbKbDxe→UsbConfigDxe），同 SoC 家族，可直接照搬调整。

### 2.3 U-Boot → Mu 衔接

- `BootShim/BootShim.S:19-34`：只复制参数并 `br x5`，**不消费 DT**。
- `Resources/Configs/tb710fu.toml`：`append_dtb=false`，Mu 不接收 Linux DTB。
- `IortDtDxe.c` 只改 `/soc/iort/NAMEDNODE_UFS_95MEM`（**不要动，与 UFS 相关**），不碰 USB。
- `MemoryMapLib.c:196`：`{"USB", 0x0A600000, 0x00200000, MMAP_IO, NS_DEVICE}`——只登记内存映射，**无 MmioWrite/GPIO 编程**。

---

## 三、最小可行路径对比（等你拍板）

### 路径 A：Mu 侧驱动栈（推荐，主线）

思路：启用闭源 USB 栈，让 DWC3 在 UEFI DXE 阶段切 host + 拉 VBUS；再补 DSDT 的 xHCI 节点让 Windows 认得。

1. 在 `tb710fuPkg/Include/DXE.inc` 加入 USB Host 栈（照 j706f 顺序）：
   `UsbConfigDxe → UsbInitDxe → UsbPwrCtrlDxe → XhciPciEmulation → XhciDxe → UsbBusDxe → UsbKbDxe`
2. 解决供电：评估 `PmicGlinkDxe`（UCSI 通道）能否替代被禁用的 `PmicDxe` 完成 Type-C 角色切换 + VBUS；若不行，用 `DALTLMM` + PMIC 寄存器写代码直接拉 VBUS（需逆向高通 PMIC GPIO，风险高）。
3. 补 DSDT xHCI 节点（`_HID=PNP0D10`/`_CID`, `_CRS` 描述 MMIO `0xa600000/0xfc100` + GSIV 165/162/163, `dma-coherent`/`_CCA`），**只加 USB0，绝不碰 UFS0**。
4. 验证顺序：先目标"UEFI Shell 下键盘亮灯可用"（关掉 Windows 变量），再验 WinPE。

**优点**：完备、可复现、复用同家族二进制。**缺点**：闭源驱动 + PmicDxe abort 历史，供电链路可能卡住。

### 路径 B：U-Boot 预切 Host

思路：在 U-Boot shell 阶段（键盘还没被 Windows 碰之前）用 `usb start` 之类命令把 DWC3 切 host，拉起 VBUS，再 `booti` 进 Mu，让后续栈在"已经是 host"的状态上接管。

- **可行性存疑**：U-Boot 的 DWC3 驱动默认把口当 device（NCM console/gadget），要切 host 需 U-Boot 侧有 DRD 支持 + Type-C/PD 协商；本平台 U-Boot 是高通闭源 LK/Bootloader 魔改，未必暴露 host 切换命令。
- 即便切了，`booti` 跳进 Mu 后 `ExitBootServices` 或 DWC3 驱动重新初始化可能把控制器复位/断电回 device。
- **无法单独解决 Windows 认设备**：还是要补 DSDT 节点（路径 A 第 3 步）。

**结论**：路径 B 最多作为路径 A 的辅助（先让 VBUS 有电），不能替代路径 A。

### 推荐组合

**A 为主线 + B 的 VBUS 预置作为备选补强**。先做 A 的第 1、2、4 步（UEFI Shell 键盘亮灯），再补 DSDT（第 3 步）验 WinPE。全程不碰 UFS0。

---

## 四、待你拍板

1. 走 **路径 A（Mu 侧驱动栈）** 还是先试 **路径 B（U-Boot 预切）**？
2. 若走 A：供电那一步你倾向先试 `PmicGlinkDxe`（软件 UCSI，较安全）还是直接在 `DALTLMM`/PMIC 寄存器层拉 VBUS（较硬核）？
3. 验收第一里程碑定为"UEFI Shell 下键盘亮灯可用"是否认可？

拍板后进 Stage 2（改固件源码、另存 dbg82，不覆盖 dbg78；改前列清单+备份+等确认）。
