TB710FU WoA 显示(Ring0) / 120Hz 触控 / Firefox 防卡死 / QcomIris 全局硬解免重刷补丁 (2026-12-13)
================================================================================================

一、本补丁修复内容（无需重刷系统，可直接覆盖旧版 GPU 补丁）
1. Adreno 750 显卡驱动升级至 v1.0.14.0（KMD v1.0.12.0 + v1.8.1 D3D11 UMD）：
   - 保留 dwm.exe 强制 Ring 0 高优先级调度，修复开机黑屏/背光反复闪烁与进桌面缓慢问题，
     优化合成器调度以改善窗口拖动流畅度；
   - 升级 64/32 位 adreno740_d3d11umd*.dll 至 SharkyWoA v1.8.1，原生支持 H.264 / HEVC /
     VP9 / AV1 的 D3D11VA 硬件解码与 HDR10 色彩映射；
   - 对 64 位 adreno740_d3d11umd.dll (ARM64 + ARM64EC 共 12 处) 应用 dxbc_spv ConditionPass
     递归深度上限补丁（64 -> 6），彻底修复 Firefox 播放视频时着色器编译 O(2^N) 卡死问题。
2. Novatek NT36532 触控驱动升级至 v1.0.0.3 (tb710touch.sys)：
   - 修复触摸拖动窗口的阻塞/掉帧感，使触控拖动与 120Hz 合成器及鼠标拖动保持一致流畅。
3. 新增 Qualcomm SM8650 Iris VPU 3.3 全局视频硬件解码 (QcomIris v2.6.4.0)：
   - 部署 TB710FU 签名 VPU 3.3 固件 vpu33_4v.mbn，适配 SM8650 VideoCC 与 VPU 3.3 上下电流程，
     空闲自动断电（0% 后台占用）；
   - 安装并注册 64/32 位 WinQcomIrisMft*.dll (Media Foundation 硬解/硬编 MFT)，并授予
     AppContainer (Edge / UWP / 沙箱进程) 访问 \\.\QcomIris 与 MFT DLL 的权限；
   - 覆盖旧补丁的 ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE=0，开启全局 H.264/HEVC/VP9/AV1 硬解。
4. 全局浏览器配置：
   - 为 Edge / Chrome 配置硬件加速策略并关闭 CIG 沙箱签名拦截；
   - 若已安装 Firefox，自动写入全局 AutoConfig（defaults\pref\autoconfig.js + firefox.cfg），
     绕过 WDDM KeyedMutex 自检并全局开启 WebRender 与 D3D11VA 硬解（对所有配置生效）。

二、使用方法
1. 将压缩包传到平板并完整解压（请勿直接在压缩包内双击）；
2. 双击运行 FIX_GPU_IRIS.bat（弹出 UAC 提示点“是”）；
3. 安装完成后按提示重启平板一次即可生效。

三、手动查看有没有走硬解
方法 1（一键真机硬解自检）：
  双击本目录中的 CHECK_HWDEC.bat，确认输出：
  - QcomIris Status=OK (2.6.4.0)，GET_INFO state=2
  - 硬件解码实测通过: H.264 128x128 NV12
  - D3D11VA_Profiles=7，MFT(H264=2 HEVC=2 VP9=2 AV1=2)

方法 2（最权威 — 直接看 QcomIris 内核硬解日志）：
  播放视频时打开 C:\Users\Public\tb710_iris.log（或在 PowerShell 运行：
  Get-Content C:\Users\Public\tb710_iris.log -Tail 20 -Wait）：
  - 看到 IRIS_OPEN: slot=... codec=0(H264)/1(HEVC)/2(VP9)/3(AV1) 说明已进入硬件解码；
  - 停止播放几秒后看到 IRIS_CORE_DEINIT: idle power-off ok 说明 VPU 空闲已自动断电省电。

方法 3（Edge / Chrome 浏览器内查看）：
  播放视频时新开标签页访问 edge://media-internals（Chrome 为 chrome://media-internals），
  点开对应的视频播放器条目，查看 Video Decoder 字段：
  - 显示 D3D11VideoDecoder 且 kIsVideoDecryptingDemuxerStream=false 即为硬解；
  - 若显示 FFmpegVideoDecoder / VpxVideoDecoder / Dav1dVideoDecoder 则为 CPU 软解。
  （也可按 F12 -> 更多工具 -> Media 面板直接查看 Video Decoder）。

方法 4（Firefox 浏览器内查看）：
  1) 访问 about:support -> 媒体 -> 硬件解码支持：应显示 H264 / VP9 / AV1 / HEVC 支持；
  2) 播放视频时按 Ctrl+Shift+I 或在 about:logging 选“媒体播放”预设抓取日志，
     搜索 wmf / D3D11 可看到 wmf <编码> codec hardware video decoder - D3D11, nv12；
  3) 同时结合方法 2 看 C:\Users\Public\tb710_iris.log 是否新增 IRIS_OPEN: 记录。

方法 5（设备管理器与本地播放器）：
  - 设备管理器 -> 声音、视频和游戏控制器：应看到
    Qualcomm SM8650 Iris v3.3 Hardware Video Decoder & Encoder（无感叹号）；
  - PotPlayer 播放时按 Tab 查看硬件加速显示 DXVA / D3D11；系统“媒体播放器/电影和电视”
    播放时同步看 C:\Users\Public\tb710_iris.log 即可确认。

四、回滚方法
双击运行 ROLLBACK_GPU_IRIS.bat 并按提示重启平板，即可卸载 QcomIris 并恢复环境变量、
Firefox AutoConfig 以及旧版驱动包。

五、文件校验（SHA256）
- drivers/Adreno750/Adreno750.sys              : BC0C703BF7A3C9F30D061286B07B0F7147EFE7317CAFC1CA73AD1A2CCCBD7EC2
- drivers/Adreno750/adreno740_d3d11umd.dll     : CAEF4CFE2F33ABE51FC0FB12B18FBDDA90332FC1AA42A790CA7F6D9C0126AC31
- drivers/Adreno750/adreno740_d3d11umd_x86.dll : 7E35134DBE8D523B050CB9D122A501F40A96EB9021103E272DCD0C00E50133BE
- drivers/tb710touch/tb710touch.sys            : C3B907D02D2DB52A610EB0D8D1F29FEA929A7F8C31EC0DC315A85672794EDA98
- drivers/QcomIris/QcomIris.sys                : 080AC8D942DEC9C7D08DD69A037E993628797142D401754EBC7ECB00491F6442
- drivers/QcomIris/WinQcomIrisMft.dll          : 651C4B7317C01E6DA9BA1A1A90CDB128F36E7B034794DBF9D0DEAF5A6E7E79D8
- drivers/QcomIris/WinQcomIrisMft_x86.dll      : D31E5B8B67D56102E13DF533046C3BF1240D164ED91BE03596BD68A3A5459098
- drivers/QcomIris/vpu33_4v.mbn                : 55A609C982D0C9DA2066AD38E8BF858EA48EE80D3C3F4A63BDB776883F2D9F7F
