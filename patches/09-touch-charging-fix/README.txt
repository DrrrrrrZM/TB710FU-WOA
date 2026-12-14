TB710FU WoA 充电状态下触控长按断触免重刷修复补丁 (tb710touch v1.0.0.4, 2026-12-13)
====================================================================================

适用机型：
  联想小新 Pad Pro GT (TB710FU / SM8650 / Novatek NT36532 触控屏) Windows 11 ARM64
  驱动版本：tb710touch.sys v1.0.0.4

问题原因：
  1. 旧版 tb710touch.sys (v1.0.0.3 及更早) 未监听系统 AC/DC 电源状态，从未向 NT36532
     固件下发原厂充电抗干扰主机命令 (EVENT_MAP_HOST_CMD 0x50 <- 0x53/0x51)，导致充电时
     固件仍按电池低噪门限运行，易受充电器共模干扰影响。
  2. 旧版驱动未过滤 NT36532 的 DATA_PROTOCOL (id=30) 非坐标状态帧，充电噪声触发此类
     协议帧时虽通过校验和但不含手指坐标，驱动误判为全指抬手 (tip=0)，直接打断长按。

修复内容 (tb710touch.sys v1.0.0.4)：
  1. 补齐 NT36532 充电模式联动：监听 GUID_ACDC_POWER_SOURCE，在开机、插拔充电器、亮屏
     唤醒及固件重载时自动下发 0x53 (AC 充电抗干扰开) / 0x51 (DC 关) 并校验固件清零应答
     (rb=0x00)；触控按下期间采用无阻塞快速写入，不卡顿跟手。
  2. 加固坐标帧解析与恢复逻辑：
     - 跳过 DATA_PROTOCOL (id=30) 特殊状态帧而不释放已按住的手指（保留 0xFF/id=31 正常抬手）；
     - WDT/ESD 恢复判断对齐原厂 Linux 驱动（6 字节全 0x77 连续 >=3 帧，6 字节全 0xFD/0xFE
       连续 >10 帧，0xFE 触发前清零 ACI 错误寄存器 0x1FB605 <- 0xA5）；
     - 熄屏或固件重载前主动发送干净的抬手报告，防止粘连触点；
     - 在 C:\Windows\tb710touch.log 记录充电模式切换 (CHG) 与拦截计数 (p= / chg=)。

使用方法（无需重刷系统，通常即刻生效无需重启）：
  1. 将本压缩包传到平板并完整解压到任意目录（请勿在压缩包内直接双击）；
  2. 双击运行 FIX_TOUCH.bat（弹出 UAC 提示点“是”）；
  3. 看到安装成功及 CHG mode=... ok=1 rb=0x00 即可立即使用（若提示需要重启则按提示重启一次）。

如需回滚到安装前版本：
  双击运行 ROLLBACK_TOUCH.bat 即可自动卸载 v1.0.0.4 并恢复系统原版 tb710touch 驱动。

命令行静默参数：
  powershell -NoProfile -ExecutionPolicy Bypass -File fix_touch.ps1 -NoPrompt
  powershell -NoProfile -ExecutionPolicy Bypass -File fix_touch.ps1 -Rollback -NoPrompt

文件 SHA-256 校验：
  - tb710touch.sys : 73609967909DBF366452084CE3F9C04C8884D15D24F58F9687B90511C780DA85
  - tb710touch.inf : 84AE13683BA8D04A1AEDB1E85CDFBE205E500E47866AE8F75701A520771074E6
