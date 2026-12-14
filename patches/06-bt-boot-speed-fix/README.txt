TB710FU WoA 蓝牙驱动开机提速免重刷修复补丁 (tb710bt v1.0.0.9, 2026-12-13)
=========================================================================

适用设备：
  联想小新 Pad Pro GT (TB710FU / SM8650 / WCN7850 蓝牙) Windows 11 ARM64

问题原因：
  1. 旧版 tb710bt.sys (v1.0.0.7 及更早) 在 PnP START_DEVICE 期间同步通过 UART
     下载约 1,152 个蓝牙固件分段，每包等待依赖 SleepMs(1)。
  2. 升级新版触控驱动 (tb710touch v1.0.0.3) 改用高精度局部定时器后，开机早期
     系统全局时钟周期保持默认 15.625ms，导致 tb710bt 同步下载耗时暴涨至 ~23.5 秒，
     阻塞同一 PnP 线程（含 USBXHCI、Wininit 与 Session0Init），表现为开机转圈变长。

修复内容 (tb710bt.sys v1.0.0.9)：
  1. 固件下载期间临时启用 ExSetTimerResolution(5000) 并在完成后立即释放；
     3.2 Mbaud 传输改用有界短自旋（25us 步进、上限 1.25ms），避免每包空等 15.6ms。
  2. 将 WCN7850 固件下载与初始化改为后台异步线程执行，START_DEVICE 立即返回，
     彻底移出开机关键路径；BthPort 提前下发的 HCI 请求安全排队至就绪后放行。
  3. 修复冷开机早期 HKLM\SOFTWARE 尚未挂载导致的 MachineGuid MAC 读取竞态，
     保证已配对蓝牙设备（键鼠/耳机等）每次冷重启均保持一致的固定 MAC 地址。

实测效果：
  - 蓝牙初始化耗时：~23.45s -> ~2.03s（后台异步，不阻塞开机）
  - Kernel-PnP 驱动超时告警：2 条 -> 0 条
  - Session0InitDuration：~26.5s -> ~2.4s
  - MainPathBootTime（开机转圈到桌面）：~31.8s -> ~11.4s

使用方法（无需重刷系统）：
  1. 将本压缩包传到平板并完整解压；
  2. 双击运行 FIX_BT.bat（弹出 UAC 提示点“是”）；
  3. 安装完成后按提示重启平板一次即可生效。

回滚方法：
  安装时会自动备份原蓝牙驱动至 C:\ProgramData\TB710FU_Patches\bt_boot_20261213\backup\，
  如需还原旧版，双击运行 ROLLBACK_BT.bat 并重启平板即可。

命令行静默参数：
  powershell -NoProfile -ExecutionPolicy Bypass -File fix_bt.ps1 -NoPrompt
  powershell -NoProfile -ExecutionPolicy Bypass -File fix_bt.ps1 -Rollback -NoPrompt
