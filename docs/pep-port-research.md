# WoA PEP / S0ix 上游方案调研 + 移植路线（2026-12-10）

## 1. 问题定位（已完成）

- 电源/音量键驱动 `tb710keys` 已实机跑通（v1.0.0.5，`ENABLE_POWER_SLEEP=0`）：
  - `ACPI\TB710001`（GSIV 513）+ `ROOT\TB710KEYS` 双实例，HID 集合正确。
  - PMIC PON IRQ + PDC pin1 配置成功（`PON IRQ enable ... ok=1`），日志出现 `IRQ ack #`，**唤醒中断链路是通的**。
- 电源键请求睡眠（`PoRequestPowerIrp(...PowerSystemSleeping1)`，`st=0x103` STATUS_PENDING）后屏幕熄灭，但系统挂死，长按复位。
- 实测蓝屏：`0x133 DPC_WATCHDOG_VIOLATION`（参数 1 / 0x1E00），22:41:43，dump
  `C:\Windows\Minidump\121026-11531-01.dmp`（已拷到宿主机 `/tmp/121026-11531-01.dmp`）。
- 根因判断：**Windows 侧没有 Qualcomm PEP/RPMh 驱动**：
  - Windows 只有微软 `pdc.sys` / `kmpdc.sys`（Power Dependency Coordinator），无 `qcpep.sys` / `QCOM0F17` / `PNP0D80`。
  - ACPI 里无 PEP 设备；TB710FU 的 Mu DSDT 也没有 `PEP0` 节点。
  - `0x133` = 平台 S0ix/DRIPS 进入时 OS 等一个不存在的平台电源引擎完成，DPC 超时。

## 2. 上游方案（已找到并验证）

**`NikkaGames/QualcommPEP`**（MIT，2026）— Windows ARM64 Qualcomm PEP：
- 已克隆到 `work/woa-drivers/upstream-ref/QualcommPEP`（当前在 `sm8845` 分支）。
- 预置 SoC 分支：`sm8250 / sm8450 / sm8475 / sm8650 / sm8750 / sm8845 / sm8850 / sm8975`；
  **`sm8650` 分支目前只有 "reserve" 空提交 `fd61ec6d`，无现成实现**。
- 当前实现（SM8845）约 **50k 行**：
  - `Framework/PEP/<SoC>/` ~30k（ACPI/资源/CPU/电源），`SystemLibs/RPMh/8845` ~10k，clock/ICB/PPP ~6k。
  - 已验证 **Linux 上 clang-cl + 本地 WDK 26100 头/库可完整交叉编译**（198 obj / 201 src，3 个是同名文件覆盖 obj；
    WPP 用空 stub 的 `trace.h` + `.tmh` 占位）。脚本/环境在 `/tmp/pepbuild.sh`、`/tmp/pepstub`、`/tmp/pepshim`（临时目录，需固化）。
- INF 硬件 ID：`ACPI\QCOM0F17` / `ACPI\VEN_QCOM&DEV_0F17&SUBSYS_CUST8480`；服务 `qcpep_8480`。
- 功能：CPU 频率控制、per-core idle、cluster/platform idle（DRIPS）、UFS/设备电源、RPMh sleep/wake commit、时钟/ICB/PMIC/GPIO。
- **功能默认开关（INF 注册表）**：`CpuPerformanceEnable=1`，`IdleFeatureEnabled=0`，`IdleRpmhEnabled=0`，
  `CpuIdleEnable=1`。→ 可分阶段：**先 PEP 绑定 + CPU 频率/基础 idle（不碰 RPMh/DRIPS）**，验证稳定后再开 idle/DRIPS。

## 3. PEP 的 ACPI 契约（从上游 + 同代 SM8550 DSDT 反推）

- PEP 节点：ACPI `Device(PEP0)`，`_HID=QCOM0F17`（本板需新建）。
- 关键方法（SM8550 lemonade / venus 实测模板，`work/woa-mu/Mu-Silicium/Silicium-ACPI/Platforms/OnePlus/lemonade/Decompiled/DSDT.dsl`，PEP0 约 1880 行）：
  - `STND` → `STNX` package：`"DMPO","DMPA","DMPB","DMDS","DMPL","XMPL","XMPK","XMPT"`（资源描述名）。
  - `CTPM` → `("CORE_TOPOLOGY", 8)`，`PGDS` → DCVS。
  - `THTZ` 温度阈值回调、`LPMx/LPxC` 设备电源资源表、`_DSM` AOP QMP mailbox。
- 上游 `Framework/PEP/src/acpi/acpi_eval.c` 用 `STND`/`PREL` 查询资源方法；`PREL` 可为空（无预加载投票）。
- **TB710FU 当前 DSDT 没有 PEP0，也没有原厂 STND blob**；这是移植最大的缺口——STND 资源描述来自原厂 Windows BIOS，
  无法从 Linux DTS 完整推导。可选：借同代 SM8550 表 + 按本板 DTS 改资源，或先只做 CPU/idle（空 STND）。

## 4. 硬件真值（SM8650 / TB710FU，来自 Linux DTS，供移植 SoC 数据）

- RPMh RSC：`apps_rsc@0x17a00000`，3 个 DRV：drv-0 `0x17a00000`、drv-1 `0x17a10000`、drv-2 `0x17a20000`（各 0x10000）；
  中断 GIC SPI 3/4/5 → GSIV 35/36/37（`sm8650.dtsi:7395`）。
- Command DB：`aop-cmd-db@0x81c60000`，0x20000，no-map（`sm8650.dtsi:1736`）。
- PDC：`0x0b220000`（0x30000）+ `0x174000f0`（0x64），`qcom,pdc-ranges` pin1 → GIC SPI 481。
- CPU：6 在线（MPIDR 0x0/0x300/0x400/0x500/0x600/0x700；0x100/0x200 熔断），
  LPI PSCI：CPU PC `0x40000004`、C3 `0x41000044`、DRIPS `0x4100C344`（已写入 dbg109 DSDT）。
- 上游 RPMh sleep/wake bank 布局在 `SystemLibs/RPMh/8845/src/sleep_target.c`：
  `DRV2 ch0: 3 ACTIVE / 2 SLEEP / 2 WAKE / 1 fast-path TCS`（MOLOKAI 常量）——SM8650 需按 DTS/固件确认。

## 5. 移植路线（建议分阶段）

### 阶段 A（低风险，先做）
1. 固化 Linux 交叉编译工具链（`/tmp/pepstub`、`/tmp/pepshim`、`/tmp/pepbuild.sh` → 工作区 `work/woa-pep/`）。
2. 基于 `sm8650` 分支建 `Framework/PEP/8650`、`SystemLibs/*/8650` 目录骨架；从 8845 拷共享代码，SoC 常量留 TODO。
3. USB/GPIO/clock 等暂不接：先让 PEP 绑定 `ACPI\QCOM0F17`、注册 CPU 频率（`CpuPerformanceEnable=1`），**idle/DRIPS 保持默认关**。
4. Mu DSDT 加最小 `PEP0` 节点（`_HID=QCOM0F17`，`CTPM` 6 核拓扑，`STND` 空 package，`_DSM` 可选），
   固件 dbg110。
5. Windows 安装 PEP，验证：`qn42fe8d48765fe8`、`HID\...` 无异常、CPU 频率在任务管理器随负载变化、`powercfg /a` 无变化。
   **不按电源键睡眠、不测 S0ix**。

### 阶段 B（有风险，需你确认后做）
6. 从 lemonade SM8550 DSDT 借 `STND` 资源描述 + `_DSM` AOP QMP，按 SM8650 的 clock/ICB/PPP DTS 改资源名和地址。
7. 填 `SystemLibs/RPMh/8650/sleep_target.c`（RSC/TCS 布局）、clock/ICB/PPP 目标表。
8. 打开 `IdleFeatureEnabled=1`、`IdleRpmhEnabled=1`，先测 per-core idle，再测 platform idle。
9. 恢复 `ENABLE_POWER_SLEEP=1`（tb710keys v1.0.0.6）测睡眠/唤醒；**每次测试前保留回退路径**。

## 6. 风险与未完成

- `sm8650` 上游分支为空，无现成参考实现；STND blob、RPMh bank 布局、clock/ICB 表都要按本板硬件重建。
- 上游 `STATUS.md` 自陈：SM8845 上 DRIPS 驻留/功耗**未实测**，RPMh firmware 执行/恢复**未实测**。
- 我们刚在 dbg109 上实测到 `0x133`，说明 S0ix 路径确实脆弱；阶段 B 每次都可能再蓝屏。
- 当前安全状态：dbg109 固件在机、`tb710keys v1.0.0.5`（睡眠请求关闭）、自动睡眠/息屏超时全部设为 never。

## 7. 参考链接

- [NikkaGames/QualcommPEP](https://github.com/NikkaGames/QualcommPEP)
- [Using PEPs for ACPI services — Microsoft Learn](https://learn.microsoft.com/en-us/windows-hardware/drivers/kernel/using-peps-for-acpi-services)
- [LWN: Incompatible ACPI](https://lwn.net/Articles/1035133/)
- [Linux rpmh-rsc driver](https://github.com/mrehwald/WSL2-Linux-Kernel/commit/7a0d5009dbb73bcecc199151e6a126aa3630d820)
