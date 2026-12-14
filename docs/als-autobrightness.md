# TB710FU WoA 环境光传感器（ALS）与自动亮度适配报告

> 日期：2026-12-11
> 设备：Lenovo Xiaoxin Pad Pro GT（TB710FU / SM8650 "Lanai"）
> 系统：Windows 11 Pro ARM64 26300.9457（`<tablet-win11-ip>`）+ Arch Linux ARM 双启动（`<tablet-arch-ip>`，默认主项；经 `/dev/sda8` `/BOOT_WIN11.ONCE` 一次性进 Win11）
> 结果：**方案 A 已实机落地并通过冷重启验收**——原厂 ADSP SSC 环境光传感器已原生接入 Windows `LightSensor` 及自适应亮度。

---

## 1. 背景与适配前现状

1. **硬件与 SSC 配置已就绪，但 Windows 不可见**
   - 传感器目录 `C:\TB710_DRIVERS\tb710sensors\fs\sensors\registry\registry\` 已包含 ams-OSRAM **TMD2755 / STK6B9X** 环境光配置（含出厂标定 `lanai_tmd2755_0.json.tmd2755_0_platform.als.fac_cal` `scale=1000`）以及 `lanai_default_sensors.json.default_sensors.ambient_light`。
   - 适配前 `Get-PnpDevice -Class Sensor` 仅有 4 项：加速度计（`COL01`）、陀螺仪（`COL02`）、霍尔 Custom Sensor（`COL03`）、系统派生方向传感器（`SDO`），**无环境光传感器**，`Windows.Devices.Sensors.LightSensor.GetDefault()` 不可用。
   - 根因：`tb710batt.sys`（v1.0.0.12，唯一 GLINK/IPCRTR 宿主）在 `tb710_ipcrtr_imu.h` 中仅查询 `"accel"`/`"gyro"` 两个 SUID；`tb710sensors.sys`（v2.0.0.8，纯 WDM HID minidriver）仅定义了 3 个 TLC（`0x73`/`0x76`/`0xE1`），缺少环境光 TLC（`0x20/0x41`）。
2. **Windows 侧基础能力齐备**
   - 系统内置 `SensorsHIDClassDriver`（`sensorshidclassdriver.inf`）及 `C:\Windows\INF\sensorsalsdriver.inf`。
   - 策略键 `DisplayEnhancement\IsAutobrightnessOnByDefault = 0`，`AutobrightnessLuxToNitsCurve` 为空，`powercfg` `SUB_VIDEO ADAPTBRIGHT` AC/DC 均为 `0`。
   - WMI 背光控制可用：`DISPLAY\LEN0710\3&a45ae9f&0&UID0_0`（`WmiMonitorBrightnessMethods`，0–100 共 101 档）。
3. **Arch 侧已有成熟曲线资产**
   - `distro-arch/tb710fu-archlinux/deploy/als/gnome-extension/tb-als@tb710fu/extension.js`（v3）：12 锚点 sRGB 感知均匀曲线（6%→100%）+ 14 锚点自适应限幅偏移学习（暗/亮端 ±12%、中段 ±35%）+ 3% 硬下限 + 双速对数域 EMA（详见 `reports/tb710fu-als-curve-upstream-survey-20261124.md`）。

---

## 2. 上游 GitHub 调研与对比

### 2.1 WOA / Qualcomm SSC 环境光接入层

| 项目 / 来源 | 许可 | 实现机制 | 适用性与复用结论 |
|---|---|---|---|
| **SharkyWoA/QcomSensors**（小米 Pad 6S Pro, SM8550） | **AGPL-3.0-or-later** | WDM HID minidriver 暴露 `0x20/0x41` + `0x04D1`（0–100000 Lux）绑定 `SensorsHIDClassDriver`；QRTR/QMI `SNS_CLIENT_SVC(400)` 查 `"ambient_light"` SUID 后发 `msg_id=514`（ON_CHANGE 中断驱动），`1025` 解析 packed float32 `data[0]`=lux + accuracy | 最直接架构对标；**受 AGPL-3.0 限制严禁直接复制源码**，仅作协议与描述符规范对照；本机必须复用 `tb710batt` 唯一 GLINK 宿主 |
| **Microsoft HID ALS & Adaptive Brightness 文档** | 官方规范 | `HID_DEVICE_UP:0020_U:0041` 自动绑定 inbox `SensorsHIDClassDriver`；Win11 默认 9 档重叠桶 ALR 曲线，支持注册表 `AdaptiveDisplayBrightness\{23B44AF2-78CE-4943-81DF-89817E8D23FD}\AutobrightnessLuxToNitsCurve` 及迟滞/过渡参数 | **直接采用**，零新增进程、优先利用平台能力 |
| **1337Misom/python-ssc** / **libssc** / **Project-SunUEFI** | AGPL-3.0 等 | 印证 `"ambient_light"` SUID、`SscLightResponse { repeated float intensity=1; int32 accuracy=2; }`、`msg_id=514`（ON_CHANGE）/ `513`（连续流） | 协议交叉验证 |
| **kevinshroff/oneplus-open-windows** / **MahanYTT/s23-windows-11** | MIT / 未明示 | ALS 均为未实现状态 | 无可复用 ALS 代码 |

### 2.2 亮度曲线与学习算法层（合并 2026-11-24 调研 + 本次新增）

| 项目 | 许可 | 曲线与学习模型 | 对本机可复用点 |
|---|---|---|---|
| **valeronm/sl7-sensors**（Surface Laptop 7） | **MIT** | `lux^0.5` 单调多点曲线 + 对数光域局部乘法 `curve_warp`（半径 ≈ 55× lux，夜调不影响白天）+ 延迟锚定（EMA 稳定后配对）+ 实测 `dt` 双速 EMA（6s/1.5s）+ 2% 下限 | 若后续做用户态学习服务（方案 B），优先吸收其 `curve_warp`、延迟锚定与实测 `dt` EMA |
| **max-baz/wluma** | ISC | `(log10(lux+1), luma)` 二维 + 局部替换（0.25）+ $O(n)$ 包络中点单调曲面 | 数学严谨但实现重，暂不引入屏幕内容维度 |
| **INDIW33D/lumen** | 未明示 | 5 锚点线性 + 上限 5.0 的置信度加权平均 | 仅“加权防单次误触”思路可参考 |
| **craig-miller/asahi-brightnessd** | — | 折线表，无学习；手动调整后退让至 lux 变化 ≥75% 且 ≥5 lux | 可作可选手动退让规则 |
| **AOSP BrightnessMappingStrategy** | Apache-2.0 | 样条 + 单参数 gamma + 加权窗口 lux | 单参数 gamma 易压死暗端（1 lux→0%），不照搬 |
| **emoacht/IlluminoChecker** | MIT | 同步记录 ALS lux 与 Windows 自适应亮度决策 | 可作后续曲线校准与实测观测工具 |

---

## 3. 落地架构（方案 A）与代码改动

遵循 `AGENTS.md` 最小完整改动原则：不动 ACPI / Mu / `boot_a` / 分区，不引入 VHF/KMDF，不另建 GLINK 宿主，直接在现有两套驱动上打通原生 HID ALS：

```text
ADSP SSC (TMD2755/STK6B9X "ambient_light", ON_CHANGE msg_id=514)
  -> GLINK IPCRTR / QRTR / QMI SNS_CLIENT_SVC(400)
  -> tb710batt.sys v1.0.0.13 (\Device\TB710ADSP, IOCTL_IMU_SNAPSHOT 136 B)
  -> tb710sensors.sys v2.0.0.9 (WDM HID minidriver, TLC #4 Usage 0x20/0x41)
  -> inbox SensorsHIDClassDriver.dll (HID_DEVICE_UP:0020_U:0041)
  -> Windows.Devices.Sensors.LightSensor + DisplayEnhancementService (ADAPTBRIGHT=1)
```

### 3.1 修改清单与产物

| 文件 | 改动摘要 | 产物 / 校验 |
|---|---|---|
| `work/woa-drivers/tb710batt/tb710adsp_abi.h` | 在 `TB710_IMU_SNAPSHOT` 末尾向后兼容追加 6 个 `uint32_t` ALS 字段（`AlsSuidFound`/`AlsReqSent`/`AlsValid`/`AlsSeq`/`AlsLux`/`AlsAccuracy`，偏移 112，`TB710_IMU_SNAPSHOT_V1_SIZE=112`，总长 136 B） | 宿主 `_Static_assert` / `offsetof` 通过 |
| `work/woa-drivers/tb710batt/tb710_ipcrtr_imu.h` | 支持空 payload `sns_std_request`；新增 `"ambient_light"` SUID 查找（`512`）、ON_CHANGE 订阅（`514`）、requery 清理；新增无 FPU `TbIpcFloatToLux()`（四舍五入、钳位 `0..100000`）与 `TbIpcParseAlsEvent()`（兼容 packed/unpacked float32 + accuracy） | 宿主 C 自测 `/tmp/test_als_ipc.c` 全部断言通过 |
| `work/woa-drivers/tb710batt/tb710batt.c`<br>`work/woa-drivers/tb710batt/tb710batt.inf` | 里程碑日志新增 ALS 位（bit5/bit6）与 `ALS=...lx(acc=...)`；`TB710_IOCTL_IMU_SNAPSHOT` 兼容 112 B / 136 B 输出缓冲；版本 `1.0.0.12 → 1.0.0.13`（`12/11/2026`） | `work/woa-drivers/tb710batt/out/tb710batt.sys`<br>77,312 B<br>SHA256 `3f13d7efbbca675f86ebf7dbb1c0d8d4846e8ee06ab5e0122b4038db253b09fa` |
| `work/woa-drivers/tb710sensors/src/tb710sensors.c`<br>`work/woa-drivers/tb710sensors/tb710sensors.inf` | 新增 TLC #4 `REPORT_ID_ALS = 4`（`0x05 0x20 / 0x09 0x41`，Illuminance `0x04D1` 0–100000 Lux，`ALS_FEATURE_REPORT` 19 B、`ALS_INPUT_REPORT` 7 B，HID 描述符 886 B → 1186 B）；接入 `PollAdspImu()`、`SensorsPollThread()`、`GET_FEATURE`/`SET_FEATURE`/`GET_INPUT_REPORT`；版本 `2.0.0.8 → 2.0.0.9`（`12/11/2026`） | `work/woa-drivers/tb710sensors/out/tb710sensors.sys`<br>35,840 B<br>SHA256 `e145117880566c98e43d03eccb1a87fad8bbc43379fddaa606a21736a302c6dc` |
| `work/woa-sensors/tools/imu_snap.ps1` | 当 IOCTL 返回长度 ≥ 136 B 时追加打印 `alsSUID/alsReq/alsValid/alsSeq/alsLux/alsAcc` | 已同步至平板 `C:\TB710_DRIVERS\tb710batt_v10013\` |

---

## 4. 实机部署与分阶段验证记录

### 4.1 备份与部署
- 备份旧驱动至平板 `C:\TB710_DRIVERS\backup\20261211-pre-als\`（`tb710batt.sys` 76,688 B + DriverStore `tb710sensors.inf*`）。
- 自签名安装 `tb710batt v1.0.0.13`（`oem54.inf`）→ 经 `/BOOT_WIN11.ONCE` 冷重启进 Windows 11。
- 自签名安装 `tb710sensors v2.0.0.9`（`oem55.inf`）→ 再次经 `/BOOT_WIN11.ONCE` 完整冷重启复验。

> 注：热装 `tb710sensors` 当下曾出现一次预期的 `sensors_pd` 重连短暂失流（`aSUID=0/alsSUID=0`），冷重启后完全恢复且持续稳定。

### 4.2 最终冷重启验收结果

1. **PnP 驱动与传感器枚举（全绿）**
   - 核心设备：`ROOT\BATTERY\0000`（电池）、`ROOT\HIDCLASS\0000`（传感器）、`ROOT\SYSTEM\0001`（霍尔合盖）、`ROOT\MEDIA\0000`（扬声器）全部 `OK`。
   - 传感器类设备（5 项全 `OK`）：
     - `HID Ambient Light Sensor`（`HID\HIDCLASS&COL04\1&2D595CA7&0&0003`，硬件 ID `HID_DEVICE_UP:0020_U:0041`，自动绑定 `sensorshidclassdriver.inf` `10.0.26100.9278`）
     - `HID 3D Accelerometer Sensor`（`COL01`）
     - `HID 3D Gyrometer Sensor`（`COL02`）
     - `HID Custom Sensor`（`COL03`）
     - `Simple Device Orientation Sensor`
2. **ADSP IOCTL 实时遥测（`imu_snap.ps1`）**
   ```text
   ipcrtr=1 sns=1 port=20 aSUID=1 aReq=1 aValid=1 aSeq=64..165 A=(785,-11,554)
   gSUID=1 gReq=1 gValid=1 gSeq=63..164
   alsSUID=1 alsReq=1 alsValid=1 alsSeq=24..60 alsLux=12 alsAcc=3
   ```
   - ON_CHANGE（`msg_id=514`）在 SM8650 上直接生效，无需回退 `msg_id=513` 轮询流；`alsAcc=3`（最高精度）。
3. **WinRT 传感器接口与无回归复核**
   - `LightSensor.GetDefault().GetCurrentReading()`：持续返回 `12.0–13.0 lux`（`MinimumReportInterval = 50 ms`）。
   - `Accelerometer`：`(-0.010, -0.786, 0.555) g`；`Gyrometer`：`(0.000, -0.100, 0.000) deg/s`；`SimpleOrientationSensor`：`NotRotated`。
   - `Win32_Battery`：`Status=OK`，`BatteryStatus=2`，`EstimatedChargeRemaining=100`。
4. **Windows 原生自适应亮度状态**
   - 已执行 `powercfg /setacvalueindex SCHEME_CURRENT SUB_VIDEO ADAPTBRIGHT 1` 与 `/setdcvalueindex ... 1` 并激活方案。
   - `DisplayEnhancementService`、`SensorService`、`SensrSvc` 均处于 `Running`。
   - `HKLM\SYSTEM\CurrentControlSet\Services\DisplayEnhancementService\State\LEN07101_01_07E9_A2`：`IsAutobrightnessOn = 0x1`，`ScreenBrightnessPercent = 0x39`（57%）。

---

## 5. 风险、回滚与后续可选优化

### 5.1 已知未检项与风险
- **物理光照阶跃未现场实测**：远程环境无法用手遮挡或手电筒照射传感器，需用户在实机上检验暗/中/亮三档光照下背光跟随速度、暗端最低亮度及「设置 → 系统 → 显示 → 亮度」开关可见性。
- **盖板透光衰减待实测核对**：当前上报 SSC 原始标定值（`fac_cal scale=1000`）；若实测室内/窗边读数系统性偏低，可结合 `IlluminoChecker` 核对并在驱动或曲线中补偿。
- **显示名称未更新**：`tb710sensors.inf` 的 `DeviceDesc` 仍为 `Lenovo TB710FU Sensors (Accel + Gyro + Hall)`（不影响功能）。
- **双启动注意**：主启动项仍为 Arch Linux，Windows 内执行 `shutdown /r` 会回到 Arch，需通过 `/dev/sda8` 的 `/BOOT_WIN11.ONCE` 或手动选择再次进入 Windows。

### 5.2 回滚方法
- 关闭自适应亮度：`powercfg /setacvalueindex SCHEME_CURRENT SUB_VIDEO ADAPTBRIGHT 0` 及 `/setdcvalueindex ... 0` 后 `/setactive SCHEME_CURRENT`。
- 驱动回滚：从平板 `C:\TB710_DRIVERS\backup\20261211-pre-als\` 恢复 `tb710batt.sys` / `tb710sensors` 并冷重启；极端情况若驱动阻断开机，可在 Arch 侧离线修改 Win11 `SYSTEM` hive 将对应服务 `Start` 置为 `4`。

### 5.3 后续可选演进（待现场体验后决定）
1. **轻量微调（零新增进程）**：若 Win11 默认 9 档桶曲线暗端偏暗或过渡突兀，将 Arch v3 感知均匀曲线换算为 `lux:nits` 点表写入 `HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\AdaptiveDisplayBrightness\{23B44AF2-78CE-4943-81DF-89817E8D23FD}\AutobrightnessLuxToNitsCurve` 及迟滞/过渡时间键。
2. **方案 B（用户态学习服务）**：若需要按光照段精细记住手动亮度偏好，可关闭原生 `ADAPTBRIGHT`，新增轻量 ARM64 服务（WinRT `LightSensor` + WMI `WmiMonitorBrightnessMethods`），复用 Arch v3 基础曲线 + `valeronm/sl7-sensors` 的局部乘法 `curve_warp`、延迟锚定与实测 `dt` 双速 EMA。
