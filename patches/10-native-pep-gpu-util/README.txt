TB710FU WoA 原生 CPU 调频 PEP、插槽识别与 GPU 占用率免重刷修复补丁 (2026-12-13)
=================================================================================

适用机型：
  联想小新 Pad Pro GT (TB710FU / Qualcomm SM8650 / Adreno 750) Windows 11 ARM64

包含组件（累计兼容此前全部 UEFI 与 Adreno750 补丁）：
  1. mu-p1-win11.bin (UEFI dbg112)
     - 补齐 ACPI PPTT 拓扑表（1 个物理封装、6 个核心及 L1/L2/共享 L3 缓存结构）与
       SMBIOS Type 4 (0x41) 字段，修复任务管理器错误显示“插槽: 6”为“插槽: 1”；
     - 累计包含 3 号补丁的 SMBIOS Type 17 内存传输速率 (8448 MT/s) 修正。
  2. tb710pep.sys v1.0.1（原生 Windows PPM PEP 驱动，自动卸载旧版 tb710cpu.sys）
     - 由 Windows 原生 FxPPM 直接接管 SM8650 全部 4 个 EPSS CPU 域（Silver/Gold0/Gold1/Prime）、
       共享 L3 缓存调频及 TSENS 闭环温控（默认 72°C 上限）；
     - 向系统提供真实硬件频率反馈，修复任务管理器 CPU 频率卡死在 2.60 GHz 的问题；
     - 已统一各域标称性能刻度、设置 25 秒开机保底频率与亮屏 L3 保底（900 MHz），并默认
       关闭早期 RPMh DDR 竞争写入（ScaleDdr=0），避免开机卡顿、大核停泊及 ADSP 假死。
  3. Adreno750 v1.0.16.5 + Mesa 27.0 Vulkan ICD (vulkan_freedreno.dll / vulkan_freedreno_x86.dll)
     - 在 64 位 (ARM64X) 与 32 位 (WOW64) Freedreno/Turnip Vulkan 驱动中启用 WDDM 2.7
       D3DKMTSubmitCommand (CommandLength=8) 提交至 Node 2 (3D Virtual)，配合 Adreno750.sys
       硬件中断 (GIC_SPI 300) 围栏完成上报，修复任务管理器 GPU 使用率恒定为 0% 的问题
       （支持按进程独立统计）；
     - 自动复用并保留本机已安装的 D3D11/D3D12/OpenGL UMD，且累计包含 5/7/8 号补丁的
       GPU 调度优化、30–144 Hz 五档刷新率及 12-bit 平滑调光修复。

使用方法（无需重刷系统）：
  1. 将本压缩包传到平板并完整解压到任意目录（请勿在压缩包内直接双击）；
  2. 双击运行 FIX_PEP_GPU.bat（弹出 UAC 提示点“是”）；
  3. 安装脚本会自动校验文件完整性、备份原固件与驱动状态、卸载旧版 tb710cpu.sys、
     部署 UEFI dbg112、签名安装 tb710pep.sys v1.0.1 与 Adreno750 v1.0.16.5；
  4. 按提示重启平板一次后，任务管理器插槽=1、原生 CPU 实时频率及 GPU 使用率即同步生效。

如需回滚到安装前版本：
  双击运行 ROLLBACK_PEP_GPU.bat 并重启平板，即可自动卸载 Adreno750 1.0.16.5、
  移除 tb710pep（如安装前存在旧版 tb710cpu.sys 则自动恢复）并恢复原 mu-p1-win11.bin。

命令行静默参数：
  powershell -NoProfile -ExecutionPolicy Bypass -File fix_pep_gpu.ps1 -NoPrompt
  powershell -NoProfile -ExecutionPolicy Bypass -File fix_pep_gpu.ps1 -Rollback -NoPrompt

前提要求：
  - 系统需保持测试签名模式开启（TESTSIGNING ON，本机 WOA 镜像默认已开启）；
  - 系统需已安装任意版本的 Adreno750 驱动（用于复用未改动的 D3D11/D3D12/OpenGL 组件）。

文件 SHA-256 校验：
  - mu-p1-win11.bin          : 75EEEE15EC9ABA8CF21FBFF4E5B330BC87491BEBA33D22167A7E636EC80F6851
  - tb710pep.sys             : 12BAAD67AFB21893AB83948F473E34DE05399F51EE304BD38F764B455EDB34AB
  - Adreno750.inf            : 4D024C03B5669417479CB300B7A41D04226B4051D3165500B468C025679879D2
  - Adreno750.sys            : AFC0F4BBCC05DC9B0913C56D0B60652D5B468338B49AECCF97B8EDE4228B0B0A
  - vulkan_freedreno.dll     : 487A58B0EB094414EF8FD886963EB9BB464FE9CE14143D70FDDDDB22DB8482C8
  - vulkan_freedreno_x86.dll : DB3610E75257B76E9A7E0CE2E081FC757088ADE2EDC5969739393A7E0F9F70BE
