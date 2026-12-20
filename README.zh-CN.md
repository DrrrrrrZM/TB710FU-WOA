<p align="right"><a href="README.md">English</a> · <b>简体中文</b></p>

# 联想小新 Pad Pro GT（TB710FU）Windows 11 on ARM 移植项目

面向联想小新 Pad Pro GT（`TB710FU` / 高通骁龙 8 Gen 3 / SM8650）的 **Windows 11 ARM64** 完整移植源码仓库，包含原生 ARM64 UEFI U-Boot 与 Project-Silicium (Mu) UEFI 补丁及板级包、全套自研/移植 Windows ARM64 驱动源码、11 组增量热修复脚本以及纯 Fastboot 直刷打包工具链。

**适用范围**：已解锁 Bootloader 的联想小新 Pad Pro GT（`TB710FU`，SM8650，建议底包 ZUXOS 1.5.04.495；已在 12+256 实机完整验证，Mu 动态内存探测与首次开机 C 盘自动扩容支持 8/12 GB 内存与 128/256/512 GB 存储）。**请勿刷入其他机型。**

> **项目状态**：当前已封版归档供社区参考与二次开发。配套 Linux 移植见 [TB710FU-Archlinux](https://github.com/deinthoedoka/TB710FU-Archlinux)。

---

## 硬件支持状态

| 硬件子系统 | 状态 | 驱动 / 组件与说明 |
| --- | --- | --- |
| 内屏 3200×2000 | ✅ | 双 DSI + DSC（`Adreno750.sys`），支持 **30 / 60 / 90 / 120 / 144 Hz 五档无黑屏切换**、12-bit 平滑调光与双 SY7758 背光（`tb710bl.sys`） |
| GPU（Adreno 750） | ✅ | `Adreno750.sys` WDDM KMD（231–903 MHz 比例平滑调度 + 触控/切前台提频）+ Mesa 27 Turnip Vulkan 1.4 / Zink OpenGL 4.6 / DXVK D3D11 / VKD3D D3D12 + 任务管理器 GPU 占用率统计（`drivers/mesa-wddm/`） |
| 视频硬解（Iris VPU 3.3） | ✅ | `QcomIris.sys` SM8650 VideoCC + VPU 3.3 驱动（`drivers/tb710iris/`）+ Media Foundation MFT，支持全局 H.264 / HEVC / VP9 / AV1 硬解 |
| 触控与主动手写笔 | ✅ | `tb710touch.sys`（Novatek NT36532，120/144 Hz 同步、AC/DC 充电抗干扰防断触、触控即时提频广播） |
| 四扬声器与双麦克风 | ✅ | `tb710audio.sys`（PortCls WaveRT + Topology：4× AW88461 TDM 功放 + WCD9395 SoundWire 双麦，支持播录并发） |
| Wi-Fi 7（WCN7850） | ✅ | `tb710wcn.sys`（GICv3-MBI PCIe 中断桥）+ 修补版 `qcwlanhmt8380` + 断连/节能稳定性修复 |
| 蓝牙（WCN7850） | ✅ | `tb710bt.sys`（GENI UART14 @ 3.2 Mbaud，后台异步下载固件不阻塞开机，支持 Classic + BLE + A2DP；暂不支持 SCO/HFP 通话） |
| 三摄像头 | ✅ | `tb710cam.sys`（AVStream + 软件 ISP：后置 OV13B10 + GT9772B 对焦、前置 GC13A2、微距 GC02M1） |
| 离线人脸解锁 | ✅ | `tb710face`（Windows Credential Provider DLL + LocalSystem 服务，基于 OpenCV Zoo YuNet / SFace ONNX 模型） |
| 传感器与自动旋转/亮度 | ✅ | `tb710sensors.sys`（ADSP FastRPC SSC HID：环境光自动亮度、三轴加速度计与自动旋转、三轴陀螺仪） |
| 皮套霍尔合盖 | ✅ | `tb710lid.sys`（TLMM GPIO66 接入 Windows 原生 `GUID_DEVICE_SYS_BUTTON` / `LIDACTION` 合盖策略） |
| 电池、充电与 USB-C Host | ✅ | `tb710batt.sys`（唯一 ADSP GLINK 4 通道总控：PMIC 电量、音频 GPR、IPCRTR IMU、FastRPC，含 PM8550B eUSB2 外接键鼠/Hub 修复） |
| 原生 CPU 调频与温控 | ✅ | `tb710pep.sys`（接入 Windows 原生 FxPPM 接管 4 个 EPSS CPU 域 + L3 + TSENS 闭环温控 + 触控/启动提频）+ `tb710boost.exe` 前台切换助手；Mu UEFI 修正 SMBIOS 8448 MT/s 与 1 插槽 PPTT |
| 实体按键与 Modern Standby | ✅ | `tb710keys.sys`（SPMI Observer 双实例 HID 电源/音量键 + 幽灵音量条修复 + GSIV 513 唤醒中断；短时 S0ix 待机唤醒验收通过，长时待机 DRIPS 功耗未完整压测） |
| 内存识别（8 GB / 12 GB） | ✅ | Mu-Silicium 动态内存分区探测（12 GB 版本完整识别可用） |
| 原装 Pogo 键盘 + 触控板 | ⚠️ 实验性（AI 生成） | `tb710pogo.sys` — root 枚举 KMDF + VHF，QUP1 SE7 UART：原装 Pogo 键盘 + 4 触点 Precision Touchpad。**AI 生成代码，需独立审查。** 已知触控板轻触/双指轻触延迟约 200 ms，仍在调查。 |
| USB-C 外接 DP 投屏 | ❌ | 暂未在 Windows KMD 中启用 |
| 指纹 / 蜂窝 / GPS | ❌ | 指纹无 Windows 驱动；本机为 Wi-Fi 版无基带 |

---

## 引导链与纯 Fastboot 直刷架构

刷入与日常启动均无需 WinPE、无需 NBD：

```text
原厂 ABL（已解锁 Bootloader / Fastboot）
  └─ boot_a：原生 ARM64 UEFI U-Boot（v2026.10 + woa_prep）
       ├─ 自动修正 super(ESP) / userdata(Basic Data) 分区类型
       ├─ 自动将当前平板真实磁盘/分区 GUID 回填至 BCD
       ├─ 每次开机自动刷新高通 A/B 槽成功标志与重试计数，防止多次重启掉回 Fastboot
       └─ fatload super:/EFI/WOA/mu-p1-win11.bin
            └─ Project-Silicium / Mu UEFI（Platforms/Lenovo/tb710fuPkg）
                 ├─ 动态 8/12 GB 内存探测、SMBIOS Type 4/17（8448 MT/s）
                 ├─ ACPI DSDT / APIC / FACP / GTDT / MCFG / PPTT
                 └─ EFI\Microsoft\Boot\bootmgfw.efi → Windows 11 ARM64（userdata NTFS）
```

开机按住 **音量减** 可进入 U-Boot 维护菜单（USB ACM 串口控制台、Fastboot 模式、EDL 9008、U-Boot Shell）。

---

## 仓库结构

```text
bootloader/
  uboot/          原生 ARM64 UEFI U-Boot 补丁（v2026.10）、板级 DTS/env、woa_prep.c 与 AVB 打包脚本
  mu-silicium/    Mu-Silicium / Mu_Basecore / Common/Mu 补丁、tb710fuPkg 板级包、ACPI、Ext4Pkg 与调试工具
  acpi-tools/     早期 ACPI 表生成与 UEFI 内存映射审计脚本
drivers/
  wdk-defs/       纯文本 .def 导出定义与 llvm-dlltool 生成脚本（不含微软二进制）
  tb710gpu/       Adreno 750 WDDM KMD（AGPL-3.0），含五档刷新率、平滑调光、比例调度器与主机测试
  mesa-wddm/      Mesa 27.0 Freedreno/Turnip WDDM GPU 占用率补丁及 ARM64X/x86 交叉编译配置
  tb710iris/      SM8650 Iris VPU 3.3 硬解/硬编 KMD 覆盖源码（AGPL-3.0）与主机测试
  tb710audio/     4× AW88461 扬声器 + WCD9395 双麦 PortCls 驱动源码与 ACF 寄存器表生成脚本
  tb710batt/      ADSP GLINK 4 通道核心桥（电池/音频/IMU/FastRPC）与 USB-C Host 修复
  tb710bt/        WCN7850 GENI UART14 3.2 Mbaud 蓝牙 BTHX 过滤驱动（异步固件下载）
  tb710wcn/       WCN7850 GICv3-MBI PCIe Wi-Fi 中断桥与 qcwlanhmt8380 修补脚本
  tb710touch/     Novatek NT36532 触控与手写笔 HID 微驱动 + gen_nvt_fw_blob.py
  tb710pogo/      原装 Pogo 键盘 + 4 触点 Precision Touchpad（root KMDF/VHF；实验性、AI 生成）
  tb710sensors/   ADSP FastRPC SSC HID 传感器驱动（ALS / 加速度计 / 陀螺仪）与诊断脚本
  tb710cam/       SM8650 CAMSS AVStream 三摄驱动与软件 ISP
  tb710face/      离线人脸解锁 Credential Provider 与 LocalSystem 服务
  tb710pep/       Windows 原生 FxPPM PEP CPU/L3/温控驱动 + tb710boost.exe 前台提频助手与主机测试
  tb710cpu/       旧版 CPU/L3/RPMh DDR 调频驱动（供参考）
  tb710bl/        双路 SY7758 背光驱动
  tb710keys/      SPMI Observer 电源/音量实体键 HID 驱动与 S0ix 唤醒中断
  tb710lid/       皮套霍尔（GPIO66）原生 Windows 合盖开关驱动
  tb710gpuprobe/  GPU MMIO/SMMU 早期探测驱动
  pep-toolchain/  QualcommPEP clang-cl 交叉编译垫片
  win-ssh/        可选 Windows OpenSSH 配置脚本（已脱敏，不含个人公钥）
patches/          11 组增量热修复安装/回滚脚本与说明（仅脚本与配置，不含预编译二进制）
packaging/        纯 Fastboot 直刷 Windows 11 ARM64 镜像构建与刷机脚本
tools/            gpt_audit.py UFS GPT 红线分区安全审计工具
docs/             脱敏后的架构设计、蓝屏排障与硬件适配技术报告
```

各子模块构建与使用详见：[bootloader/uboot/README.md](bootloader/uboot/README.md)、[bootloader/mu-silicium/README.md](bootloader/mu-silicium/README.md)、[drivers/README.md](drivers/README.md)、[patches/README.md](patches/README.md) 与 [packaging/README.md](packaging/README.md)。

---

## 快速开始（从源码构建）

1. **前置准备**：已解锁 Bootloader 的 TB710FU、完整的离线 EDL 全分区备份；Linux x86_64 构建机（含 `clang` / `lld-link` / `llvm-dlltool`、Python 3、`iasl`），以及自备的 Windows 11 ARM64 ISO/`install.wim` 与 WDK 26100 头文件。
2. **构建 U-Boot（`boot_a.img`）**：按 [bootloader/uboot/README.md](bootloader/uboot/README.md) 打补丁、合入 overlay，并用本机原厂 `boot_a.img` 作为 AVB 头模板打包。
3. **构建 Mu-Silicium（`mu-p1-win11.bin`）**：按 [bootloader/mu-silicium/README.md](bootloader/mu-silicium/README.md) 拉取对应基线 commit、应用补丁并编译 `tb710fuPkg`。
4. **构建驱动**：运行 `drivers/wdk-defs/gen_libs.sh` 生成 `.lib` 导出库，按 [drivers/README.md](drivers/README.md) 从本机备份准备所需专有固件，再执行各驱动目录下的 `build.sh`。
5. **打包与纯 Fastboot 刷入**：参考 [packaging/README.md](packaging/README.md) 构建 `super_esp.img` 与 `win11_userdata.img` 并刷机；自签测试驱动需保持 BCD `testsigning on`。

---

## 仓库不包含的内容

为保证仓库轻量、干净与合规，以下大体积构建产物及隐私/专有文件**未**提交入库：

- Windows 11 ARM64 ISO、`install.wim` / `install*.swm`、WinPE 镜像与 `.img` 刷机镜像
- 所有预编译构建产物：`mu-p1-*.bin`、`boot_*.img`、`.sys`、`.dll`、`.exe`、`.obj`、`.lib`、`.cat`、`.cab`、`.zip`、`.7z`
- 厂商专有固件（`novatek_nt36532_fw.bin` / `nvt_fw_blob.h`、`vpu33_4v.mbn`、`gen70900_*`、`gmu_gen70900.bin`、`qcwlanhmt8380` / `bdwlan*` / `wlanfw20.mbn`、`hmtbtfw20.tlv` / `hmtnv20.*`、`bd_addr.bin`、设备提取的 `sensors/fs/`）
- 微软 WDK 26100、`llvm-mingw` 工具链、Windows 系统文件及人脸识别 ONNX 模型（请从 OpenCV Zoo 自行下载）
- 个人设备数据：`persist.img`、GPT 备份、蓝屏转储 `.dmp`、摄像头测试照片、SSH 密钥与本机凭据

---

## 致谢与许可

上游致谢与固件提取说明见 [CREDITS.md](CREDITS.md)。本仓库脚本、文档与自研 TB710FU 驱动采用 MIT 许可（[LICENSE](LICENSE)）；`bootloader/uboot/` 遵循 GPL-2.0+；`bootloader/mu-silicium/` 遵循 BSD-2-Clause-Patent；`drivers/tb710gpu/`、`drivers/tb710iris/`、`drivers/mesa-wddm/` 及 `drivers/tb710audio/tb710mic_hw.c` 遵循 GNU AGPL-3.0。

## 免责声明

刷机存在风险，本项目不提供任何担保。**绝不**擦写 `persist`、`modemst1`、`modemst2`、`fsg`、`fsc`、`devinfo`、`frp`、`keystore`、`ssd`、`secdata`、`uefivarstore`、`cdt`、`ddr`，也不要回滚旧的 Android 原始 `userdata` 镜像（QTEE 防回滚）。任何分区操作前请务必留存完整离线 EDL 备份。
