TB710FU WoA CPU/GPU 调度流畅度与触控提频深度优化补丁 (2026-12-13)
======================================================================

适用机型：
  联想小新 Pad Pro GT (TB710FU / Qualcomm SM8650-AB / Adreno 750) Windows 11 ARM64

补丁内容与修复项（累计兼容并保留此前 1~10 号全部补丁的 UEFI / 触控 / 显卡 UMD 修复）：
  1. 原生 CPU 调频与提频引擎 tb710pep.sys v1.2.1（自动卸载旧版 tb710cpu.sys）
     - 修正 SM8650 异构核心性能刻度（HeteroScale=1），消除大核停放和插电不如离电流畅问题；
     - 永久关闭早期 RPMh DDR 竞争降频（ScaleDdr=0），彻底杜绝 ADSP 假死引发的无法充电、
       无声音、视频播放卡顿；
     - 修复 92°C 断崖降频与温控恢复死锁，改为 96°C 平滑降频 / 103°C 安全保护（大核优先、小核保底）；
     - 内置 0 ms 触控提频（TouchBoost）、内核级冷启动进程提频（ProcNotify）与跨驱动广播，
       触控与打开应用时 CPU + GPU 同步瞬间拉频，空闲后平滑回落省电。
  2. 触控驱动 tb710touch.sys v1.0.0.5
     - 累计包含 9 号补丁的全部充电抗干扰与防断触修复；
     - 新增手指按下即时触发 \Callback\Tb710PepBoost 提频信号，显著提升 144 Hz 滑动跟手度。
  3. 显卡调度驱动 Adreno750.sys v1.0.16.6
     - 恢复 Adreno 750 默认最低档 231 MHz（空闲 300 ms 自动回落至 231 MHz 省电）；
     - 改用 45% 目标利用率比例平滑调度器（prop45），用满 SM8650-AB 原生 12 档（231~903 MHz），
       消除旧版 500 <-> 903 MHz 锯齿抖动，默认安全锁顶原生 903 MHz（规避 SM8650-AB 1000 MHz 掉频卡顿）；
     - 接入 \Callback\Tb710PepBoost：触控即提频至 500 MHz、应用启动/切换即提频至 680 MHz；
     - 自动复用本机现有全部 D3D11 / D3D12 / OpenGL / Vulkan UMD（完整保留 10 号补丁的 GPU 使用率统计）。
  4. 零轮询前台切换加速助手 tb710boost.exe（11 KB 原生 ARM64）
     - 通过系统 WinEvent Hook 监听前台窗口切换（空闲 CPU 占用 0%），即时通知 tb710pep 与 Adreno750
       同步提频 500 ms；计划任务支持任意登录用户自动启动。
  5. 系统级流畅度与插电/离电一致性调优
     - 创建并启用独立电源方案 TB710FU Smooth-Balanced：对齐插电(AC)与离电(DC)调度策略、保留 1 颗大核常驻、
       缩短频率检查间隔至 15 ms、缩短降频抖动，兼顾流畅与续航；
     - 调优 Win32PrioritySeparation (0x26)、SystemResponsiveness (10) 及 MMCSS (Window Manager / Games)
       高优先级，并将 Windows Defender 后台扫描限流至 20% 且低优先级（保持实时防护开启）。

使用方法（无需重刷系统）：
  1. 推荐先安装 10 号补丁（获取 UEFI PPTT 单插槽修复与 Mesa 27.0 Vulkan GPU 使用率统计），
     本补丁也可直接独立安装于任意已装 Adreno750 驱动的 TB710FU WoA 系统；
  2. 将本压缩包完整解压到平板任意目录（请勿在压缩包内直接双击）；
  3. 双击运行 INSTALL_BOOST.bat（弹出 UAC 提示点“是”）；
  4. 按提示重启平板一次后，全部驱动与 CPU/GPU 调度优化即完整生效。

一键无损回滚：
  双击运行 ROLLBACK_BOOST.bat 并重启平板，即可自动还原安装前的显卡/触控/CPU 驱动、
  移除 tb710boost.exe 与计划任务、切回原电源方案并还原全部注册表/MMCSS/Defender 设置。

命令行静默参数：
  powershell -NoProfile -ExecutionPolicy Bypass -File install_boost.ps1 -NoPrompt
  powershell -NoProfile -ExecutionPolicy Bypass -File install_boost.ps1 -Rollback -NoPrompt

前提要求：
  - 系统需保持测试签名模式开启（TESTSIGNING ON，本机 WOA 镜像默认已开启）；
  - 系统需已安装任意版本的 Adreno750 与 tb710touch 基础驱动。

文件 SHA-256 校验：
  - tb710pep.sys   : DA94E8D41DB5A0AF3805BA32800C2154389B42217EACA6C66E2E67A34D343429
  - tb710boost.exe : C942B2C056B4A487000B8AB7B9BDD69C29FBAB4DF9E566B935EE38AA898CE7FE
  - tb710touch.sys : DA7DD1A363189E02050E1F7BBD06700EC89FDEFE0C2F63179AB784E06160FBC7
  - tb710touch.inf : 673D995B03D6686885EE872C86069C5A66A1E16213E3876BC472C9C4DAFAEEDA
  - Adreno750.sys  : C0E44D2B9447F81F33E11EAB80CBB1A762F6E6666A737217D8346ED4CCB2FCCB
  - Adreno750.inf  : 2461075773547C64DE52EAE4ABA819BA447A48336F44175969019C09C59EAC2B
