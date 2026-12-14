TB710FU WoA 屏幕刷新率修复及 144Hz / 90Hz 启用免重刷补丁 (2026-12-13)
======================================================================

适用机型：
  联想小新 Pad Pro GT (TB710FU / SM8650 / Adreno 750 / NT36532 3200x2000 屏)
  驱动版本：Adreno750.sys v1.0.16.2（自动保留本机已安装的 D3D11/D3D12/Vulkan/OpenGL UMD，不降级）

解决的问题：
  1. 修复在 Windows 显示设置中将刷新率从 120Hz 切换到 120Hz 以下（60Hz / 30Hz 等）时
     出现黑屏并需等待 15 秒倒计时恢复的问题（根因：KMD TgDescribeAllocation 硬编码
     返回 120Hz，导致 DWM 交换链与目标模式不匹配循环关闭背光）。
  2. 补齐 SM8650 DSI v2.8 时序双缓冲锁存（DSI_TIMING_DB_MODE / DSI_TIMING_FLUSH）
     与 DPU10 INTF 同步刷新。
  3. 启用屏幕原厂恒定 bitclk（1.198 GHz）全部 5 档刷新率：
     144Hz / 120Hz / 90Hz / 60Hz / 30Hz（含双 DSI 广播 LP DCS 切换，零黑屏零花屏）。

使用方法（无需重刷系统）：
  1. 将本压缩包传到平板并完整解压到任意目录；
  2. 双击运行 FIX_REFRESH.bat（弹出 UAC 提示点“是”）；
  3. 安装完成后按提示重启平板一次，即可在“设置 -> 系统 -> 屏幕 -> 高级显示器”中自由切换
     144Hz / 120Hz / 90Hz / 60Hz / 30Hz。

如需回滚到安装前版本：
  双击运行 ROLLBACK_REFRESH.bat 并重启平板即可自动移除 1.0.16.2 并恢复系统内原 Adreno750 驱动包。

文件 SHA-256 校验：
  - Adreno750.sys : 301D14E1DAE6F48B44609AB4C028F5537CE1A6EC4D34E478583863513A81DA52
  - Adreno750.inf : F81EFFEBB44CFF3B3FDA7012906D081EF5283F77DC36B1E09874FDAB20297FB0
