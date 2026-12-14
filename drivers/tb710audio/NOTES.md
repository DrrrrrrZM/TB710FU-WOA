# tb710audio — Lenovo TB710FU (SM8650) PortCls audio driver

Port of the working SM8550 Samsung S23 driver (`work/woa-drivers/upstream-ref/s23-windows-11/drivers/s23audio/`)
to this board. Everything below is either copied from that donor, taken from the SM8650 device tree /
kernel sources in `work/scx-build-20261130`, or generated from the stock ACF file. Guesses are listed
as guesses in §6.

## 1. Files

| file | lines | what |
|---|---|---|
| `tb710aud_hw.c` | 2016 | Hardware engine: GPR client, PRM clocks, AudioReach graph, TDM endpoint, APPS-SMMU, GENI I2C + 4× AW88461, pump thread, volume |
| `tb710audio.cpp` | 1054 | PortCls WaveRT + Topology miniport (donor structure, `CUnknownBase`, no `stdunk.lib`/`__chkstk`) |
| `tb710aud_hw.h` | 128 | Engine API + the `TB710ADSP` IOCTL ABI from DESIGN.md §4 |
| `tb710audio.inf` | 109 | Root-enumerated `Root\TB710Audio`, service `tb710audio`, `StartType=3` |
| `build.sh` | 68 | clang + lld-link build (no MSVC, no WDK toolset) |
| `tools/acf2regs.py` | 214 | ACF → register table generator (validating parser) |
| `aw88461_acf_regs.h` | 99 | generated: 74 music-profile pairs + 4×3 per-slot overlay pairs = 344 B of table |

Build (clean, `-Wall -Wextra -Werror` on the C file, `-Wall -Wextra` on the donor C++ file):

```
=== 1/3 compiling tb710aud_hw.c (ARM64 C, -Werror) ===
=== 2/3 compiling tb710audio.cpp (ARM64 C++ PortCls) ===
=== 3/3 linking tb710audio.sys ===
-rwxr-xr-x 1 asus asus 38912 12月  9 19:09 out/tb710audio.sys
```

`.sys` size: **38912 B (38.0 KiB)**. Imports: `ntoskrnl.exe` (33) + `portcls.sys` (8); both import
libraries were generated from the tablet's own binaries (`work/woa-drivers/wdk-arm64/lib/`), so a
successful link means every symbol exists on the device. No `__chkstk`, no `stdunk`, no C++ runtime.

## 2. Transport: the donor's GLink stack is gone

Deleted from the donor: `GlinkInitAndOpen`, `GlinkPollOnce`, `GlinkSendData`, the SMEM item parser,
SMP2P, CMD_DB/RPMh TCS writes, AOSS QMP, `LoadElfSplitSegments`, `BootAdspFresh`, all SMC/PIL calls,
and the app-side cache maintenance (the ring is `MmNonCached`).

In its place, `Tb710AdspGprSend()` opens `\??\TB710ADSP` with `ZwCreateFile` (PASSIVE_LEVEL,
`FILE_SYNCHRONOUS_IO_NONALERT`) and issues `TB710_IOCTL_GPR_SEND`. The donor's
`GprSendSync(dst, src, token, opcode, payload, plen, expRsp)` signature is kept 1:1 on top of it, so
every APM/PRM payload builder below is byte-identical to the donor's. On open the driver also issues
`TB710_IOCTL_ADSP_STATE` and logs `glink/pmic_rtr/rx/tx/dropped`.

Two transport-level deviations worth knowing:

* PRM commands now use `SrcPort = 0x2000` (`CLIENT_GPR_PORT`). The donor passed `7`, which is not a
  valid GPR source port; DESIGN.md §4 fixes the audio source port at `0x2000`.
* `TB710_IOCTL_GPR_SEND` is the only primitive in the ABI, so a data-buffer submit doubles as the
  poll that returns earlier `DATA_DONE` packets. The pump thread therefore does one blocking submit
  per iteration; the ADSP paces it (a send blocks until a response exists). `MaxInFlight` only
  decides how hard to back off when we are running ahead. Upgrade if `tb710batt` ever grows an async
  RX notification. (`shortcut:` comment in `SubmitOneChunk`.)

## 3. AudioReach graph and TDM endpoint

GRAPH_OPEN payload (identical to the donor except the sink module), as logged by
`[HW] graph open layout:`:

```
2 sub-graphs : stream 0x4001 (dir 2 = playback, perf mode 2, scenario 1)
               dev    0x4002 (dir 2,               perf mode 2, scenario 1)
2 containers : stream 0x5001 (cap 0x0B001001 = GC, graph pos 1, stack 8192, proc domain 2)
               dev    0x5002 (cap 0x0B001001 = GC, graph pos 4, stack 8192, proc domain 2)
module list  : stream/stream container: 0x6001 WR_SHARED_MEM_EP (0x07001000) ip0/op1
                                        0x6002 PCM_DEC        (0x07001005) ip1/op1
                                        0x6003 PCM_CNV        (0x07001003) ip1/op1
               dev/dev container:       0x6010 TDM_SINK       (0x0700100E) ip1/op0
connections  : 0x6001.1 -> 0x6002.2
               0x6002.1 -> 0x6003.2
               0x6003.1 -> 0x6010.2
```

After GRAPH_OPEN: `SHARED_MEM_MAP_REGIONS` (pool 3, 1 region, the WaveRT ring physical address with
the `AUDIO_SMMU_SID_BITS` tag), then **one** `APM_CMD_SET_CFG` (120 B) with:

```
+0x00 APM_CMD header            payload_size = 104
+0x10 PARAM_ID_TDM_INTF_CFG     0x0800101B  param_size 28  (struct tb710fu_tdm_intf_cfg, 44 B packed)
     miid 0x6010 | lpaif 0 | intf 1 | sync_src 1 | data_out_en 1 | slot_mask 0xF |
     nslots 8 | width 32 | sync_mode 0 | invert 0 | delay 0 | reserved 0 | 4 B pad  -> 48 B
+0x40 PARAM_ID_HW_EP_MF_CFG     0x08001017  param_size 16
     rate 48000 | bit_width 32 | num_channels 4 | data_format 0x09001000 (PCM) | 4 B pad -> 32 B
+0x60 PARAM_ID_HW_EP_FRAME_SIZE_FACTOR 0x08001018  param_size 8
     frame_size_factor 1 | 4 B pad                                                  -> 24 B
```

Byte layout verified against `struct tb710fu_tdm_intf_cfg` (`audioreach.c:1880-1990`): offsets
param_data 0/4/8/12, lpaif 16, intf 20, sync_src 24, data_out_en 26, slot_mask 28, nslots 32,
width 34, sync_mode 36, invert 38, delay 40, reserved 42 — identical. Then two more SET_CFGs:
PCM output format for `PCM_DEC`/`PCM_CNV` and the `WR_SHARED_MEM_EP` media format, both at the host
stream width (16 or 32 bit, stereo), and the gain parameter (§5). Only then PREPARE + START.

The endpoint stays stereo while the TDM frame is 4×32-bit: `PCM_CNV` converts 16/32-bit stereo to the
32-bit/4-channel frame, which is what the board tplg does
(`MultiMedia1 → WR_SHARED_MEM_EP → PCM_DEC → PCM_CNV → MFC → logger → Secondary TDM0`). `MFC` and
the logger are not in the graph (the donor omits them too).

## 4. ACF parse (tools/acf2regs.py)

`work/firmware/tb710fu-collected/aw882xx_acf.bin` (3504 B) is an `aw88395`-style ACF container:

```
project P805  vendor awinic  size 3504  ddt_size 0x200  ddt_num 8  stride 0x40  hdr_offset 0x50  ver 1
dde0: aw88461 ch=0 profile=0  type=2 data_type=4 off=0x250 size=0x16c     -> music ch0, 74 pairs, crc 0x00004a38
dde1: aw88461 ch=0 profile=10 type=2 data_type=4 off=0x3bc size=0x16c     (monitor variant, unused)
dde2: aw88461 ch=1 profile=0  ...            off=0x528                    -> music ch1, 74 pairs, crc 0x00004a4a
dde3: aw88461 ch=1 profile=10 ...            off=0x694                    (unused)
dde4: aw88461 ch=2 profile=0  ...            off=0x800                    -> music ch2, 74 pairs, crc 0x00004a68
dde5: aw88461 ch=2 profile=10 ...            off=0x96c                    (unused)
dde6: aw88461 ch=3 profile=0  ...            off=0xad8                    -> music ch3, 74 pairs, crc 0x00004a7a
dde7: aw88461 ch=3 profile=10 ...            off=0xc44                    (unused)
per-slot overlay regs: 0x06, 0x07, 0x08
```

* Profile names: the ACF carries no name strings. `dev_profile` = `AW88395_PROFILE_MUSIC` (0) is the
  register table the vendor driver loads (`aw88461.c: aw88461_load_profile`); `dev_profile` = 10 is
  the second (monitor) variant. `dev_index` 0..3 is `awinic,audio-channel` = the TDM slot.
* Every section is validated before it is used: bin-header version `0x01000000`, type 0, data
  version 1, `bin_data_len == 4 + reg_num*4`, the byte-sum checksum, the `{0xff00,0}` terminator as
  the last counted pair, and every register inside the `aw88461.c` whitelist
  (3..0x1F, 0x30..0x38, 0x3A..0x3F, 0x50..0x6D). A bad byte anywhere aborts with a message.
* Generated tables: `g_Aw88461AcfMusic` = 74 pairs (296 B) of the channel-0 music profile, and
  `g_Aw88461TdmSlot[4][3]` = the `{0x06,0x07,0x08}` values of channels 0..3 (48 B). Those three
  registers are the *only* difference between the four channel profiles, and they are the TDM
  configuration: 0x06 bit 10 = serial-data-line select (0x25E8 for slots 0/1 on data0, 0x29E8 for
  slots 2/3 on data1), 0x07 bits 11:0 = 0x5000/0x5111/0x5222/0x5333 = 32-bit data, 32-bit frame,
  slot 0..3. (Decoding of 0x06/0x07 bit fields: `aw88461.c: aw88461_hw_params` writes
  `GENMASK(7,6) = width, GENMASK(5,4) = frame` into 0x06; the ACF's low 10 bits 0x1E8 = width 3
  (32 bit) + frame 2 (32 bit) + 8, i.e. already 32-bit-capable.)
* Runtime overrides copied from `aw88461.c`: 0x03 → 0xFFFF, 0x04 → force PWDN|AMPPD|HMUTE|ULS_HMUTE
  and remember TXEN, 0x05 → remember the profile volume and start fully attenuated.

## 5. Amplifiers and volume

* 4× AW88461, 7-bit addresses 0x34/0x35/0x36/0x37, reset GPIO 9/8/2/60, GENI SE `0x00990000`
  (i2c_hub_4). GENI clock numbers and pins are from the SOC sources, not guesses:
  `gcc_qupv3_i2c_s4_clk` enable `0x52008 BIT(14)`, halt `0x17074`, RCG `0x17078`;
  core `BIT(8)`/`0x23004`; AHB `BIT(7)`/`0x23000`; SDA/SCL = gpio72/gpio73 function `i2chub0_se4`
  (func 1). TDM pins gpio121/122/123/124 = `i2s1_sck/data0/ws/data1` (func 1), TLMM layout
  `mux_bit 2, drv_bit 6, egpio 12, oe 9, out 1` from `pinctrl-sm8650.c`.
* Reset sequence and power sequencing follow `sound/soc/codecs/aw88461.c`: assert (drive high),
  1 ms, release, 2 ms, read the chip ID from register 0x00, expect `0x2308`; soft reset `0x55AA` to
  register 0x00; load the ACF; on start PWDN→0, wait PLL_LOCK, AMPPD→0, wait BOOST_READY|PLL_LOCK
  (+SWITCHING when the noise gate is off), check FAULTS, TXEN, unmute, set volume; stop reverses it.
* I²C framing: `aw88461.c` is an **8-bit register address with a big-endian 16-bit value** (3-byte
  write, 2-byte read with the STOP/starts of `i2c-qup`); DESIGN.md and the task assumed 16-bit
  address + 16-bit data (4-byte). Both are implemented; the probe reads the chip ID with 8/16 first,
  logs both attempts, and switches to 16/16 if 8/16 does not identify all four amps
  (`[AW] amp<n> @0xNN chip id=0x.... framing=8/16BE`). The ACF's 16-bit register field fits either
  way because its high byte is always 0.
* Volume: the topology still exposes the donor's `KSPROPERTY_AUDIO_VOLUMELEVEL` (−96…0 dB,
  0.5 dB step, default −18 dB) and `KSPROPERTY_AUDIO_MUTE`, but the level goes to the ADSP as
  `APM_PARAM_ID_GAIN 0x08001006` (`{u16 gain; u16 reserved}`, `param_size 4`) targeted at the
  `WR_SHARED_MEM_EP` module instance. The amps keep one fixed level:
  `AW88461_AMP_EXTRA_ATTEN` (0 = the ACF value) added to the ACF profile volume; tune that constant
  for the amp-side ceiling. Gain mapping is Q13 with `0x2000` = 0 dB (Linux's
  `VOL_CTRL_DEFAULT_GAIN`) and one halving per 6 dB, verified at load by an assert-based self-check
  that logs `[HW] gain self-check ... pass|FAIL`.

## 6. Guesses (and where to correct them)

| guess | value used | correction point |
|---|---|---|
| **APPS-SMMU SID/mask** for the audio LPAIF context | donor's SM8550 list `{0x1001, mask 0x0080}`, `{0x1061, 0}` | table `g_Tb710SmmuSids` at the top of `tb710aud_hw.c`; runtime `HKLM\SYSTEM\CurrentControlSet\Services\tb710audio\Parameters\SidOverride` (DWORD, replaces the first SID with mask 0). Every attempt logs `[SMMU] mapped SID 0x%x mask 0x%x -> SMR[%u] ...`, plus SIDR0/SIDR1 decode. |
| **TDM bit clock id** | `0x102` (`Q6PRM_LPASS_CLK_ID_SEC_MI2S_IBIT`, `q6prm.h`) | `Parameters\TdmClkId` (DWORD) |
| **TDM bit clock frequency** | `12,288,000` Hz = 8 slots × 32 bit × 48000 (arithmetic in the comment above the constant) | `Parameters\TdmClkHz` (DWORD); mainline's `MI2S_BCLK_RATE` is 1,536,000 for a 2-ch 32-bit frame, so that is the first fallback to try |
| **ADSP gain unit** | Q13 linear, `0x2000` = 0 dB | `TB710_GAIN_UNITY_Q13` / `Tb710GainQ13()`; `[HW] gain %u Q13 ... -> ok|FAIL` shows what the ADSP answered |
| **AW88461 I²C framing** | 8-bit reg + 16-bit BE value (auto-detected, see §5) | nothing to set; the log says which framing identified the chips |
| **AW88461 TDM-mode registers** | none invented: slots/data-line come from the ACF per-channel profiles (§4) | re-run `tools/acf2regs.py` if a new ACF ships |
| amp-side digital ceiling | `AW88461_AMP_EXTRA_ATTEN = 0` (ACF value) | that constant |

Not guessed (verified in `work/scx-build-20261130`): GENI base/clock/pins, TLMM functions and bit
positions, reset GPIO numbers and polarity, TDM endpoint parameters, TDM pin numbers, ACF contents.

## 7. Logging and bring-up order

Everything goes to `C:\Windows\tb710audio.log` (32 KiB ring, flushed on state changes) with the
prefixes `[HW] [GPR] [TDM] [SMMU] [AW] [RT]`; `grep -c "\[SMMU\]"` etc. over SSH is the debugging
interface. Expected order per the DESIGN.md acceptance ladder:

```
[HW] params: ... ; [HW] gain self-check ... pass
[GPR] ADSP state: glink=1 ...          <- 1. transport alive
[GPR] SPF state = 1 (AudioReach alive) <- 1. ADSP speaks AudioReach
[TDM] PRM core req ... ok / [TDM] PRM clk req id=0x102 hz=12288000 -> ok   <- 3. clocks
[TDM] TLMM gpio121..124 cfg=...
[SMMU] SIDR0/SIDR1 -> ... ; [SMMU] mapped SID ... ; [SMMU] identity CB[n] ready
[HW] graph open layout: ... ; [TDM] intf cfg: ... ; [TDM] hw ep mf: ...     <- 2. GRAPH_OPEN/SET_CFG
[AW] amp0..3 chip id=0x2308 framing=... ; [AW] 4x AW88461 configured ...   <- 4. amps
[HW] Stream STARTED ...
```

If the TDM endpoint is rejected (`[TDM] endpoint SET_CFG rejected`), the first things to check are the
clock id/rate (log line above) and whether the SM8650 firmware wants `num_channels = 2` in
`PARAM_ID_HW_EP_MF_CFG` instead of 4 (`TDM_EP_CHANNELS`).

## 8. Risks

* The SM8650 APPS-SMMU SID is the one constant the driver cannot derive; a wrong SID means the ADSP
  faults on the first DMA rather than the driver failing loudly. `SidOverride` exists for that.
* The gain parameter's unit is a guess; if wrong, volume moves the wrong way. The amps are safe
  (fixed level) either way.
* The ADSP transport belongs to `tb710batt.sys`; if that driver is not loaded, `\??\TB710ADSP` is
  missing and every `[GPR] open` line says so while playback returns `STATUS_DEVICE_NOT_READY`.
* Nothing was deployed or run on hardware: this build is compile + link + ACF-parse verification only.
