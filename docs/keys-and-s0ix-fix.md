# TB710FU WoA 电源键/音量键与 S0ix 睡眠/唤醒完整修复报告（2026-12-11）

- **设备**：Lenovo XiaoXin Pad Pro GT（`TB710FU`，SM8650 / Lanai，6 核在线 MPIDR `0x0, 0x300, 0x400, 0x500, 0x600, 0x700`）
- **系统**：Windows 11 Pro ARM64 26300（`<tablet-win11-ip>`）+ Arch Linux（`<tablet-arch-ip>`）
- **结论**：电源键、音量键及 Windows 原生 Modern Standby（S0ix）睡眠/唤醒已完整修复并实机验收通过。`0x133` 中断风暴蓝屏与 `0xA0` PSCI 参数非法蓝屏均已根除，两次 >35s 静置待机及多次连续电源键/合盖待机唤醒全部正常，无新蓝屏与阻塞项。

---

## 一、硬件真值（DTS + 内核源码 + 实机日志核对）

| 按键 | PMIC / SID | 外设 | PPID | 实机 APID / Owner | 寄存器 | 有效位 |
|---|---|---|---|---|---|---|
| 音量加 | PM8550 / SID 1 | GPIO6 @ `0x8D00` | `0x18D` | `0x22F` / EE0 | `RT_STS 0x10` | bit0，`0`=按下（低有效） |
| 音量减 | PMK8550 / SID 0 | PON resin @ `0x1300` | `0x013` | `0x215` / EE0 | `RT_STS 0x10` | bit6，`1`=按下 |
| 电源 | PMK8550 / SID 0 | PON pwrkey @ `0x1300` | `0x013` | `0x215` / EE0 | `RT_STS 0x10` | bit7，`1`=按下 |

- **SPMI Arbiter v7**：`ver=0x70010000`、`feat=0x80060380`；core `0x0C400000`、cnfg `0x0C42D000`、obsrvr `0x0C440000`、chnls `0x0C500000`，`EE=0`；observer 读事务必须先写 `+0x04 = 0`。
- **唤醒中断链路**：PMK8550 PON QPNPINT（`0x1311..0x1316`，双边沿 + `LATCHED_CLR` + `EN_SET`）→ SPMI arbiter `CHNLS + 0x100/0x108 + 0x1000 * apid` → PDC `0x0B220000`（`version=0x030200`）pin 1（`0x114`，Level-High + Enable）→ GIC SPI 481 → ACPI **GSIV 513**（`0x201`，Windows 翻译为 `vector=0x0B00, irql=0x0B`）。

---

## 二、根因定位与排查结论

### 1. 原生按键通路缺失与 HID 集合拆分
- 原固件 DSDT 无按键/PON 节点，Windows 侧无 SPMI/PMIC 按键驱动。
- 混合描述符（单设备同时挂 Consumer Control 与 System Control）无法被 Windows 正常识别为系统电源键；拆分双实例后，`ACPI\TB710001`（纯 System Control `0x81`，PID `0x7101`）正确接入 Windows 原生 `PBUTTONACTION = 0x1`（睡眠），`ROOT\TB710KEYS`（纯 Consumer Control `0xE9/0xEA`，PID `0x7100`）负责音量±。

### 2. `0x133 DPC_WATCHDOG_VIOLATION` 根因（推翻“缺 Qualcomm PEP”误判）
- 解析 `reports/woa-133-evidence/121026-11531-01.dmp`（`(0x1, 0x1e00, 0xfffff802c26083c0, 0x0)`），调用栈 `SP+0x160` 命中 `tb710keys.sys+0x25d4`（反汇编确认为 **`Tb710KeysIsr`**）。
- 旧版 `tb710keys`（≤ v1.0.0.5）存在三处内核缺陷：
  1. 电平触发 GSIV 513 在 DIRQL 11 返回 `TRUE` 前未屏蔽/清除 arbiter 中断，休眠/核停泊时 worker 无法调度，引发无限重入中断风暴直至 `0x133`；
  2. ISR 在 DIRQL 11 直接调用 `KeSetEvent`（违反 `IRQL <= DISPATCH_LEVEL` 约束）；
  3. `SpmiChAckPon` 仅清 arbiter `PMIC_ARB_IRQ_CLEAR`，未清 PMIC `PON_IRQ_LATCHED_CLR (0x14)`。
- v1.0.0.4 曾手动调用 `PoRequestPowerIrp(..., PowerSystemSleeping1)`，在仅支持 S0ix 的系统上发起非法 S1 请求。

### 3. 15~30s 静置待机触发 `0xA0 INTERNAL_POWER_ERROR` 根因
- 实机两次静置待机均触发 `0xA0 (0xBEEF, 0x8003, 0xC4000001, 0xFFFFFFFE)`（`121126-12703-01.dmp`、`121126-11375-01.dmp`），即 `PSCI_CPU_SUSPEND (0xC4000001)` 返回 `-2`（`PSCI_RET_INVALID_PARAMETERS`）。
- 反汇编 `ntoskrnl.exe` 并读取转储栈 `0xfffff8013ebd8b00` 证实：Windows 实际传入的 `power_state` 为 **`0x4200C344`**（非法），而非 SM8650 合法的 `0x4100C344`。
- 原因：`dbg109` 的 `DSDT.dsl` 中 `CLUS._LPI` 将 `EntryMethod` 写成 `0x01000040`，Windows `fxppm` 合成父子容器状态时叠加 `Level ID (0x01000000)` 导致高位变成 `0x42`；对照 `OnePlus/kebab` DSDT 应为 **`0x00000040`**。

### 4. S0ix 熄屏高频轮询与 1ms 时钟阻塞
- `tb710keys` 熄屏后两实例仍每 10ms 轮询；
- `tb710touch` 全程锁定 `ExSetTimerResolution(10000u, TRUE)`（1ms）且熄屏后仍每 4ms 轮询 SPI；
- `tb710lid` 熄屏后仍每 20ms 轮询 TLMM GPIO66。

---

## 三、修改与部署清单

| 组件 | 路径 / 产物 | 版本 / 校验 | 核心改动 |
|---|---|---|---|
| **Mu 固件 (`dbg110`)** | `work/woa-mu/mu-p1-tb710fu-dbg110-lpi-fix.bin`<br>平板 `/EFI/WOA/mu-p1-win11.bin` | `4,194,416 B`<br>`crc32 c9486f08`<br>`sha256 7a7ccce5...19d160` | `DSDT.dsl`：`CLUS._LPI` `EntryMethod` `0x01000040` → `0x00000040`（iasl 0 errors，6440 B）；保留 `_LPI` 容器、`PON0`（`TB710001` GSIV 513）与 `Tb710KeysDxe` |
| **`tb710keys`** | `work/woa-drivers/tb710keys/out/tb710keys.sys` | **v1.0.0.6** (`oem51.inf`, `16,896 B`) | ISR 改为 DIRQL 屏蔽并清 arbiter → `KDPC` → Worker 清 `PON_IRQ_LATCHED_CLR` 后重开使能；接入 `GUID_CONSOLE_DISPLAY_STATE`，熄屏切纯中断阻塞等待（唤醒后 250ms 去抖窗），`ROOT` 实例熄屏暂停轮询；移除 `PoRequestPowerIrp` |
| **`tb710touch`** | `work/woa-drivers/tb710touch/out/tb710touch.sys` | **v1.0.0.1** (`oem52.inf`, `268,800 B`) | 接入 `GUID_CONSOLE_DISPLAY_STATE`：熄屏释放 `ExSetTimerResolution(10000u, FALSE)` 并暂停 4ms SPI 轮询，亮屏恢复 |
| **`tb710lid`** | `work/woa-drivers/tb710lid/out/tb710lid.sys` | **v1.0.0.3** (`oem53.inf`, `15,872 B`, `sha256 349d5277...`) | 接入 `GUID_CONSOLE_DISPLAY_STATE`：熄屏轮询由 20ms 退避至 250ms，亮屏恢复 20ms |

---

## 四、实机验收结果（`2026-12-11 07:56:02` 启动 → `08:05:52` 采样）

1. **设备与稳定性**：
   - `ACPI\TB710001\0`、`ROOT\TB710KEYS\0001`、`ACPI\NVT36532\0`、`ROOT\SYSTEM\0001` 全部 `OK`，系统无问题设备。
   - 零意外重启、零新蓝屏（最新 minidump 仍为修复前 `06:57:31` 的 `121126-11375-01.dmp`，近 40 分钟无 Event ID `41`/`1001`）。
2. **Modern Standby（`sleepstudy_dbg110.html` + `Kernel-Power` 506/507/172）**：
   - 共记录 **11 次完整待机/唤醒周期**，`BlockerGroups` 全空：
     - `08:02:39 → 08:03:15`（**35.7s**）：`Power Button` 进入 → `Power Button` 唤醒
     - `08:03:27 → 08:04:05`（**37.4s**）：`Power Button` 进入 → `08:03:34` `Adaptive Connected Standby` 断网（ID 172）→ `08:04:05` `Power Button` 唤醒并恢复网络
     - `08:04:12 → 08:04:55`：连续 5 次短/中时长（1.0s / 1.0s / 11.7s / 1.7s / 8.6s）全部正常唤醒
     - `07:56:50 → 07:56:58`：4 次合盖/开盖（`Lid`）全部正常进出待机
   - `08:02–08:04` 电量读数保持 `28950 → 28950 mWh`。
3. **驱动日志**：
   - `C:\Users\Public\tb710keys.log`：成对记录 `IRQ ack #25..#32` 与 `KEY ev#`（超过 32 条后按 `IrqLogs < 32` 限流），无中断风暴。
   - `C:\Windows\tb710touch.log`：`NT36532 OK fw=0x16 sclkDiv=2`，唤醒后触控正常上报。
   - `C:\Windows\tb710lid.log`：`gpio66` `CLOSED`/`OPEN` 切换正常。
   - `C:\Windows\tb710bl.log`：双路 SY7758 正常（`MasterOk=1 FollowerOk=1, ok=1 err=0`）。

---

## 五、备份与回退方式

- **固件回退**（在 Arch `<arch-host>` 下执行）：
  - 上一版备份：`/EFI/WOA/mu-p1-win11.bin.bak-dbg109-20261211`
  - 原基线备份：`/EFI/WOA/mu-p1-win11.bin.bak-dbg106-20261210`
  - DSDT 源码备份：`work/woa-mu/Mu-Silicium/Platforms/Lenovo/tb710fuPkg/AcpiTables/DSDT.{dsl,aml}.bak-dbg109-20261211`
- **驱动回退**（Windows 管理员 PowerShell）：各驱动目录下运行对应安装脚本（如 `install_keys.ps1 -Uninstall`）或通过 `pnputil /delete-driver oemXX.inf /uninstall /force` 卸载。

---

## 六、遗留项与待验证

1. **长待机功耗与 DRIPS 驻留未测**：亮屏态 `Get-Counter` 显示 `% c1 time = 96.76`、`% c2/% c3 = 0`；本次待机会话均 < 1 分钟，SleepStudy 标记 `hasTrace=False`，尚未测得 5~30 分钟以上长待机的 SW/HW DRIPS 驻留率与掉电速度。
2. **电源超时策略未恢复**：排障期间已将 `standby-timeout-ac/dc` 与 `monitor-timeout-ac/dc` 设为 `0`（从不），确认长待机稳定后可按需重新开启。
3. **UEFI 菜单按键未验**：`Tb710KeysDxe` 已编入 `dbg110`，按用户选择暂未在 Mu 菜单实测。
4. **`tb710keys.log` 文件尾残留**：驱动每次启动从偏移 0 覆盖写未截断旧文件，日志末尾可见旧启动残留行，不影响运行。
