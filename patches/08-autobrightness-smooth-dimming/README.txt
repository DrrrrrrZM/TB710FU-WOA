TB710FU WoA 自动亮度与 12-bit 平滑调光免重刷补丁 (2026-12-13)
==================================================================

适用机型：
  联想小新 Pad Pro GT (TB710FU / SM8650 / Adreno 750 / NT36532 3200x2000 屏)

包含驱动：
  1. tb710sensors.sys v2.0.0.11（传感器 HID 驱动）
  2. Adreno750.sys    v1.0.16.3（显示内核驱动；自动保留本机已安装的 D3D11/D3D12/Vulkan/OpenGL UMD，
     且已包含 7 号补丁的 144/120/90/60/30 Hz 五档刷新率修复）

解决的问题：
  1. 修复自动亮度完全不随环境光变化的问题：
     根因是旧版 tb710sensors.sys 的 HID Array 枚举项使用了 0-based 范围（Logical Minimum 0），
     导致 Windows HidP_GetUsages 按 1-based 索引解析时发生偏移，SensorsHid.dll 将全部传感器判定为
     SensorState_Error (3) 并把光感样本标为 PKEY_SensorData_IsValid = FALSE，被 DisplayEnhancementService
     全部丢弃。
     新版已修正全部 4 个传感器集合（光感/加速度计/陀螺仪/霍尔）的 1-based 枚举范围与状态值，补齐
     ALS 相对/绝对灵敏度阈值（0xE4D1 + 0x14D1）与 AutoBrightnessPreferred (0x04E2)，并在启报切换时
     立即重发缓存采样。
  2. 修复自动亮度与亮度条调节呈阶梯跳变、不够平滑的问题：
     在 Adreno750.sys 的 DispBrightThread 中实现 0.1% 分辨率（0..1000）的 12-bit 感知平滑渐变
     （约 100 Hz 指数缓动插值，静止时 0 占用，息屏/亮屏保持瞬切且防止息屏重亮）。

使用方法（无需重刷系统）：
  1. 将本压缩包传到平板并完整解压到任意目录；
  2. 双击运行 FIX_AUTOBRIGHTNESS.bat（弹出 UAC 提示点“是”）；
  3. 安装完成后按提示重启平板一次（重启可让 ADSP sensors_pd 恢复连续实时传感流）；
  4. 重启后即可在“设置 -> 系统 -> 屏幕 -> 亮度”中体验自动亮度与平滑调光（遮挡/强光照射
     顶部环境光传感器可即时测试）。

如需回滚到安装前版本：
  双击运行 ROLLBACK_AUTOBRIGHTNESS.bat 并重启平板，即可自动卸载移除 tb710sensors 2.0.0.11
  与 Adreno750 1.0.16.3 并恢复系统 DriverStore 中原有驱动包。

文件 SHA-256 校验：
  - tb710sensors.sys : A30043AD55CE1EB03C2FB9FA1C450AE16995811D6C88370C74E754C76521CC1E
  - tb710sensors.inf : 9E0295709D4B9381B6B303D83707DBFFA550A4276CF122FBBA578FA9EE2A601D
  - Adreno750.sys    : E29A9B58D636AA5CCBC10E66030C01377581998C17C8E1F561205AA628187B4A
  - Adreno750.inf    : 16CD2CD43C275B61149DCBCCFDC707B6D301C66DE0AE41A2548B726C6E2C043B
