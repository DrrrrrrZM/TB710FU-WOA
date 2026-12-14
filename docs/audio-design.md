# TB710FU WoA 扬声器适配 — 设计与接口（2026-12-09）

## 1. 硬件真相（全部有出处，不是猜的）

| 项 | 值 | 出处 |
|---|---|---|
| SoC | SM8650 (Snapdragon 8 Gen 3) | — |
| 功放 | **4× Awinic AW88461**（不是 AW882xx 系列名字，ACF 里芯片名 `aw88461`） | `work/firmware/tb710fu-collected/aw882xx_acf.bin`、DTS |
| 功放 I²C | `i2c_hub_4` = GENI SE base **0x00990000**，地址 0x34/0x35/0x36/0x37 | `sm8650.dtsi:2721`、原厂 `android-tb710fu-stock.dts:2391` |
| 复位脚 | amp0=GPIO9, amp1=GPIO8, amp2=GPIO2, amp3=GPIO60（ACTIVE_HIGH） | 原厂 DTS `reset-gpios` |
| 音频链路 | LPASS **SECONDARY_TDM_RX_0**（MODULE_ID_TDM_SINK `0x0700100E`），8 slot × 32 bit，rx mask `0xf` | `sm8650-lenovo-tb710fu-kshim.dts` + tplg |
| TDM 引脚 | gpio121 sck / gpio123 ws / gpio122 data0 / gpio124 data1 | 同上 |
| 图 | `Lenovo-TB710FU-tplg.bin`：MultiMedia1 → WR_SHARED_MEM_EP → PCM_DEC → PCM_CNV → MFC → logger → Secondary TDM0 Playback | tplg 字符串 + 内核 `audioreach.c` |
| ADSP | 已由现有栈拉起来（`tb710batt` 经 GLINK 读 ADSP battmgr）；GLINK 走 SMEM 0x81D00000 + IPCC 0x0406000 | `tb710batt.c` |
| 校准 | persist `/factory/audio/aw_cali.bin`、`aw_cali_f0.bin`（各 40 B，4 组 ASCII 十进制数） | `debugfs` 导出，见 §6 |

### TDM 端点参数（原厂 AGM 抓包，内核 `audioreach.c:1886` 有同一份）
`PARAM_ID_TDM_INTF_CFG (0x0800101B)`：
`lpaif_type=0, intf_idx=1, sync_src=1, ctrl_data_out_enable=1, slot_mask=0xf,
nslots_per_frame=8, slot_width=32, sync_mode=0, invert=0, delay=0`
再跟 `PARAM_ID_HW_EP_MF_CFG (0x08001017)`（rate 48000 / bits 32 / ch 4 / PCM）与
`PARAM_ID_HW_EP_FRAME_SIZE_FACTOR (0x08001018) = 1`。

## 2. 上游检索结论（GitHub）

| 项目 | 平台 | 可复用性 |
|---|---|---|
| [SharkyWoA/QcomAudio](https://github.com/SharkyWoA/QcomAudio) | SM8550 小米 Pad 6S Pro | 全套 AudioReach+GPR+ADSP PIL 源码（AGPL），但功放写死 6×CS35L43、I²S，无 TDM/无 AW88461 |
| kevinshroff/oneplus-open-windows `OpenAudio` | SM8550 OnePlus Open | 开源 PortCls WaveRT，功放 3×TFA9873，靠充电驱动 IOCTL 转发 GPR |
| 0Re0-8192/rm9-windows-arm64 | **SM8650** RedMagic 9 Pro | 同 SoC 参考，但**无音频**（确认没人做过 SM8650 WoA 音频） |
| s23-windows-11 `s23audio` | SM8550 S23 | **最合适的底座**：2819 行硬件引擎 + 1044 行 PortCls，模块化，CS35L43 可替换 |

结论：**没有任何现成项目支持 TDM + AW88461**。唯一可行路线是拿 `s23audio` 做底座改板。

## 3. 架构决策

Windows 上同一 ADSP↔APPS GLINK FIFO 只能有一个 owner（两个驱动各自 poll 会互相吞包）。
`tb710batt` 已经是 owner（PMIC_RTR 通道），所以：

```
tb710batt.sys（ADSP 传输 owner，原有电池功能不变）
  ├─ 通道 1: PMIC_RTR_ADSP_APPS   → 电池 GET 查询（原有）
  ├─ 通道 2: adsp_apps            → GPR（新增）
  └─ 控制设备 \Device\TB710ADSP + 符号链接 \??\TB710ADSP（新增）

tb710audio.sys（PortCls WaveRT + Topology，新写）
  ├─ 经 \??\TB710ADSP 的 IOCTL 收发 GPR（不再自己碰 SMEM/GLINK）
  ├─ APPS SMMU 映射 + Stage ring（自带 DMA，不与电池冲突）
  ├─ PRM 时钟请求（LPASS core + TDM1 IBIT）
  ├─ TLMM 引脚 mux（gpio121/122/123/124）+ AW88461 复位 GPIO
  └─ GENI I²C@0x990000 写 4× AW88461（ACF 寄存器表）
```

## 4. IOCTL ABI（tb710batt → tb710audio）

设备名 `\Device\TB710ADSP`，符号链接 `\??\TB710ADSP`，`METHOD_BUFFERED`，`FILE_WRITE_ACCESS`。

```c
#define TB710_IOCTL_GPR_SEND   CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define TB710_IOCTL_ADSP_STATE CTL_CODE(FILE_DEVICE_UNKNOWN, 0x802, METHOD_BUFFERED, FILE_READ_ACCESS)

typedef struct {            /* GPR_SEND 输入 */
    ULONG DstPort;          /* 1 = APM, 2 = PRM */
    ULONG SrcPort;          /* 由 audio 侧固定 0x2000 */
    ULONG Token;
    ULONG Opcode;
    ULONG PayloadLen;       /* 0..1024 */
    UCHAR Payload[1024];    /* APM/PRM 参数体，不含 GPR 头 */
} TB710_GPR_SEND_REQ;

typedef struct {            /* GPR_SEND 输出 */
    NTSTATUS Status;        /* STATUS_IO_TIMEOUT / STATUS_SUCCESS */
    ULONG    RspOpcode;     /* 响应 opcode（0x0200xxxx） */
    ULONG    RspStatus;     /* IBASIC_RSP_RESULT 里的 status，或 SPF state */
    ULONG    PayloadLen;
    UCHAR    Payload[1024];
} TB710_GPR_SEND_RSP;

typedef struct {            /* ADSP_STATE 输出 */
    ULONG GlinkReady;       /* adsp_apps 通道 OPEN_ACK 已收到 */
    ULONG PmicRtrReady;
    ULONG RxPackets, TxPackets, RxDropped;
} TB710_ADSP_STATE_RSP;
```

GPR 包格式（与 Linux `gpr.c` / s23 完全一致，24 字节头）：

```
u32 hdr0 = (numHeaderWords(6) << 4) | ((total_len & 0xFFFFFF) << 8);
u8  hdr[4] = { GPR_DOMAIN_ADSP(1), GPR_DOMAIN_APPS(2), 0, 0 };
u32 src_port @8；u32 dst_port @12；u32 token @16；u32 opcode @20；
payload @24（长度 = total_len - 24）
```

`TB710_IOCTL_GPR_SEND` 在 PASSIVE_LEVEL 内阻塞等响应，超时 2 s；期间继续服务电池轮询。

## 5. 功放 AW88461 关键点

- 寄存器访问：I²C 7bit 地址 + **16 bit 寄存器地址 + 16 bit 数据**（与 CS35L43 的 32/32 不同）。
- 上电顺序：RESET 拉低 ≥1 µs → 释放 → 等 ≥1 ms → 读 ChipID（期望 `0x2046`/`0x1846` 族）→ 写 ACF profile 0 → 写 TDM 模式（I²S/TDM、slot、32 bit）→ 开 PLL/AMP。
- 必须写 **TDM 模式**：4 个 amp 分别吃 TDM slot0..3（`sound-channel` 0..3 与原厂一致）。
- ACF（`aw882xx_acf.bin`）里有 project `P805` / chip `aw88461` 的多组 profile 寄存器表，直接按表下发，不手抄。

## 6. persist 校准（`/factory/audio`）

| 文件 | 40 B 内容（ASCII） | 含义（按 AWINIC hal 约定） |
|---|---|---|
| `aw_cali.bin` | `6629 6688 6659 6818` | 4 只喇叭的 **Re**（mΩ）→ 6.629/6.688/6.659/6.818 Ω |
| `aw_cali_f0.bin` | `2133 2073 578 594` | 4 只喇叭的 **F0**（0.1 Hz）+ 部分 Q 值，见报告 §校准 |

用途：喇叭保护（过冲/温升模型）与低音补偿。Windows 侧作为 `PARAM_ID` 之外的**软件限幅基准**：
按 Re 最低那只（6.629 Ω）算安全电压，避免小阻抗单元先烧。

## 7. 验收台阶（每步都有可观测证据）

1. `TB710_IOCTL_ADSP_STATE` → GlinkReady=1，且 `GET_SPF_STATE` 返回 0：
   证明 Windows 侧能跟 ADSP 的 AudioReach 说话（**这一步就成了 80% 的架构验证**）。
2. GRAPH_OPEN（WR_SH_MEM → TDM_SINK）返回 0。
3. PRM 时钟 vote 返回 0 + TDM 引脚有波形（逻辑分析/示波器，或 amp 侧报 I²S lock）。
4. 4× AW88461 ChipID 读通。
5. `Speakers (TB710FU)` 端点出现，播放 1 kHz 正弦，喇叭出声。
6. 音量/限幅调校 + 冷启动自恢复。

## 8. 风险与回滚

- 改 `tb710batt` 有把电池打挂的风险 → 部署前把旧 `tb710batt.sys` 备份到 `C:\Windows\System32\drivers\` 旁边的 `.bak`，并留 `pnputil` 回滚脚本。
- ADSP 侧异常（graph 打不开）最多影响音频，不动 boot_a / ACPI / 分区。
- 绝不做：直接写 LPASS 寄存器绕过 ADSP、改 ACPI 加假设备、动 `wcd939x` Type-C 路径。
