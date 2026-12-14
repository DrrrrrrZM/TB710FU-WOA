TB710FU WoA 内存速率与动态调频免重刷修复补丁 (2026-12-12)
=============================================================

一、问题根因
1. 显示层（SMBIOS 单位与字段缺陷）：
   原 Mu-Silicium UEFI 的 DDRInfoDxe 返回的是内存时钟频率（2739 MHz），
   SmBiosTableLib 未按 DDR 规范换算为传输速率 MT/s（×2），直接写入 SMBIOS Type 17，
   导致任务管理器只显示 2739 MT/s；同时 MaxSpeed 因只取频率表最后一项（未启用槽位）
   而异常显示为 3。
2. 性能层（缺少运行时 DDR 调频）：
   UEFI 启动后硬件停留在标称频点 2736 MHz（5472 MT/s），Windows 侧缺少 PEP/BWMON，
   原 tb710cpu.sys 只调 CPU 与 L3，未通过 RPMh MC0/SH0 动态拉升内存频率，
   因此高负载下内存带宽被卡在约 26–28 GB/s，无法跑满 SM8650 LPDDR5X 的 4224 MHz（8448 MT/s）。

二、本补丁修复内容（无需重刷系统）
1. 升级 tb710cpu.sys 至 v1.2.0：
   新增 SM8650 CMD-DB + APPS RPMh RSC DRV2 (TCS 2) 的 MC0/SH0 动态调频，
   空闲/息屏自动回落低频省电，中高负载自动拉升至 4224 MHz（8448 MT/s），
   并与现有 TSENS 温控、省电模式及息屏策略联动。
   （实测单线程内存拷贝 28.5 -> 38.4 GB/s，6 线程 26.3 -> 43.1 GB/s）
2. 更新 WOA 分区 UEFI 固件（EFI\WOA\mu-p1-win11.bin，自动备份原文件）：
   修正 SmBiosTableLib 遍历全部启用频点并正确换算为 MT/s，
   重启后任务管理器与 WMI 将显示正确速率（8448 MT/s）。

三、使用方法
1. 将本压缩包传到平板并完整解压；
2. 双击运行 FIX_DDR.bat（自动请求管理员权限）；
3. 动态调频即时生效；按提示重启一次平板后，任务管理器显示即可更新。

四、回滚方法
在管理员 PowerShell 中运行：
  .\fix_ddr.ps1 -Restore
即可自动恢复原 tb710cpu.sys 与原 mu-p1-win11.bin。

五、文件校验（SHA256）
- tb710cpu.sys    : 084C43807E9A8FC2A360941A2299F4A9F60EC888ABAB344F2B2F5B1994D18ADA
- mu-p1-win11.bin : EE45094A56F0857FF04A0508C4442FB0DCAE21D16413558F8A35D1BB671CDA54
