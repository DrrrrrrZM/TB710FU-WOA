# tb710pogo — original TB710FU Pogo keyboard + Precision Touchpad (UART over VHF)

> **AI-GENERATED CONTENT NOTICE / AI 生成内容声明**
>
> The source code, host tests, build scripts, install scripts and documentation
> in this directory were drafted and iteratively edited primarily by an AI coding
> assistant (**DeepSeek Harness / `deepseek-v4.1-flash`**) under the direction
> of a human contributor. The human contributor supplied requirements, hardware
> access, real-device logs and acceptance decisions. **This is an explicitly
> AI-generated contribution, not independently reviewed production code.**
> AI output can be wrong, incomplete or unsafe; maintainers must review and test
> it before merge or use. See [`AI_GENERATED.md`](AI_GENERATED.md).
>
> 本目录中的驱动源码、主机测试、构建/安装脚本和文档主要由 AI 编程助手
> **DeepSeek Harness / `deepseek-v4.1-flash`** 在人类贡献者指导下生成并迭代，
> 人类贡献者提供了需求、实机访问、设备日志和验收判断。这是**明确标识的
> AI 生成内容，不是已通过独立审查的生产代码**；可能存在错误或遗漏，
> 合并/使用前必须由维护者独立审查和验证。详见 [`AI_GENERATED.md`](AI_GENERATED.md)。

## Status

This directory adds the Windows-side driver for the **original Pogo magnetic
keyboard cover + Precision Touchpad of the Lenovo TB710FU** (SM8650). It is a
root-enumerated KMDF function driver that creates a virtual HID device through
VHF; it is not a HIDClass minidriver and does not depend on an ACPI device node.

- **Driver version:** `1.0.0.18` (`tb710pogo.inf`, `ROOT\TB710POGO`, HIDClass,
  KMDF 1.15, `LowerFilters=vhf`, VID `17EF` / PID `61BA`).
- **Maturity: experimental / community review requested.** Earlier revisions
  were brought up on TB710FU hardware and used for keyboard and touchpad logs;
  this exact revision is a diagnostic-enabled development build and still needs
  full regression.
- **Known limitations:** touchpad tap / physical-button click latency has been
  observed around 200 ms in v1.0.0.16/v1.0.0.17 logs and the host-side cause is
  still under investigation. Earlier snapshots had touchpad ordering/lifecycle
  regressions; v1.0.0.18 keeps the v1.0.0.16 strict-FIFO fix and the v1.0.0.17
  physical descriptor but has not yet been fully re-validated on hardware.
  See [Known issues](#known-issues-and-unfinished-work).

## Hardware facts

| Item | Value |
| --- | --- |
| Transport | QUP1 SE7 UART, **not** USB HID; no dual-mode/USB switch implemented |
| SE / UART | `0x00A9C000`, mapping `0x4000`, **921600 8N1** |
| UART pins | TLMM GPIO62 (TX) / GPIO63 (RX), `qup1_se7` mux 1 |
| Plug / control | GPIO81 low-active insertion detect, GPIO100 TX-enable, GPIO137 wake (no IRQ wired yet) |
| Clocks | `GCC_QUPV3_WRAP1_S7_CLK`; QUP >= 2.5 uses 14.7456 MHz / OVS16 / div1, older path 29.4912 MHz / OVS32 |
| Power | PM8550B `vreg_l1b_1p8` / `vreg_l8b_1p8` must already be supplied by the separate T5 `boot_a` image. This driver **does not write RPMh or SPMI**. |
| Wire protocol | OWB PPP framing (`7E 7E FF ... 7E`), `0x7D` escaping and scrambling. Event `0x11` keyboard, `0x12` consumer, `0x13` touchpad, `0x16` uplink. |
| HID IDs | Keyboard report ID1, Consumer ID2, Touchpad/PTP ID3; feature IDs 4..7 |
| Touchpad | Four virtual contacts; logical X `0..3211`, Y `0..1879`; physical X `87.0 mm`, Y `49.0 mm` in the 546-byte v1.0.0.17 report descriptor |

Firmware for the Pogo accessory and the tablet-specific U-Boot/DTB power setup
are **not** part of this directory.

## Source layout

| File | Purpose |
| --- | --- |
| `pogo.c` | KMDF/VHF device lifecycle, 546-byte HID report descriptor, Get/SetFeature callbacks, worker integration, HID queues, touch/key/consumer report bridging, power callbacks and diagnostic hooks |
| `pogo_hw.c/.h` | TLMM/GPIO and QUP1 SE7 UART initialization, GCC vote/clock setup, plug detection, teardown |
| `pogo_proto.c/.h` | OWB PPP framing, `0x7D` escape, scrambler and frame parser |
| `pogo_keys.c/.h` | Keyboard/Consumer translation, F-row/FnMode handling and held-volume repeat behavior |
| `pogo_scan.c/.h` | Monotonic 100 us PTP Scan Time allocator |
| `pogo_touch.c/.h` | Touch report block builders and buffer sanitization helpers |
| `pogo_button.c/.h` | Pure Button1/Button2 30 ms stable-state debounce |
| `pogo_diag.c/.h` | Preallocated in-memory diagnostic ring and post-window dump (`C:\Windows\tb710pogo_diag.log`) |
| `pogo_log.c/.h` | Best-effort `C:\Windows\tb710pogo.log` plus `DbgPrint` logging |
| `pogo_ptp_hqa.h` | Static 256-byte PTPHQA status data |
| `tb710pogo.inf` | `ROOT\TB710POGO`, HIDClass, KMDF 1.15, VHF lower filter |
| `install_pogo.ps1` / `INSTALL_POGO.bat` | Target-device package verification, test signing, CAT generation and root-devnode installation (elevates by design) |
| `pack_pogo.ps1` | Builds a local package directory/zip from the build output |
| `tests/` | Host-side unit tests, HID descriptor parser checks and deterministic scheduler models |

## Runtime design

- **Root KMDF + VHF:** the driver creates its own device object and calls
  `WdfDriverCreate` / `VhfCreate` / `VhfStart`. One VHF virtual HID device exposes
  keyboard, Consumer Control and Windows Precision Touchpad collections.
  `VhfReadReportSubmit` is gated by the VHF ready callback and a private
  in-flight item. No HIDClass minidriver registration is used.
- **Keyboard / Consumer:** report IDs 1/2. F-row handling follows the Linux
  Lenovo keyboard behavior (Fn mode via consumer `0x398`, F1..F9 mappings, F7
  from keyboard usage `0x46`, plus held volume-repeat handling). The keyboard and
  Consumer queues are separate from PTP pacing.
- **PTP report:** ID3 is 29 bytes:
  `[ID=3][4 x {flags, Contact ID8, X16LE, Y16LE}][ScanTime16][ContactCount][Button1/2]`.
  The 546-byte descriptor declares four fingers, cm Unit with Unit Exponent -2,
  physical max X=870 / Y=490 (87.0 x49.0 mm), logical max X=3211 / Y=1879, and
  Scan Time physical max 65535. It is a legacy/experimental PTP layout rather
  than a copy of the OnePlus vendor driver.
- **Touch lifecycle:** a canonical raw report keeps one block per decoded
  Contact entry in raw order; Contact Count includes Tip=0 entries, released
  entries keep Confidence=1 / Tip=0 (`flags=0x01`) and their original ID and
  X/Y. After a release, an active-only removal report is queued. v1.0.0.18
  suppresses only the count-0 removal after a full lift, so the counted Tip0
  release is final. A partial lift with remaining active contacts still emits
  its non-empty active-only removal on the next tick.
- **Scheduling:** dedicated high-resolution `EX_TIMER` callback provides the
  nominal 125 Hz (8 ms) PTP tick. The PTP FIFO is a single bounded 256-entry
  ring dispatched strictly from its head; `Critical` is only an anti-eviction
  class and never bypasses an earlier raw report. Fresh movement is not
  coalesced early; movement may be dropped only when expired (>16 ms) or under
  hard-capacity pressure. Scan Time is assigned at dispatch and increases by
  80 ticks (100 us units) per PTP report.
- **Buttons:** raw `payload[2]&0x3` feeds a pure 30 ms stable-state debounce;
  only committed bits enter report byte 28 / PTP button edges. Button
  press/release events are also fed to the touch bridge's paced path.
- **Diagnostics:** `pogo_diag.c` records QPC-timed events/frames/ticks in a
  preallocated ~21 MiB nonpaged ring (65,536 x336 B) and dumps it after the
  first touch frame's 60 s window or unplug. The v1.0.0.18 header/policy
  markers are `build=diag-v1.0.0.18 ring_schema=13`, `strict_fifo_order`,
  `empty_followup_policy`, `confidence_release`, `removal_layout`,
  `button_debounce`, `sched_release_to_removal`, `sched_125hz` and
  `sched_timing`. The ring/dump is development instrumentation; assess its
  memory and privacy impact before relying on it.

The descriptor is embedded in `pogo.c` and `sizeof(g_HidReportDesc)` is used
for VHF_CONFIG; the normal log reports `VHF started, report descriptor=546 bytes`.
The current driver is built with diagnostics and verbose logging enabled.
`pogo_log.c` logs keyboard usages/modifiers for bring-up; avoid entering secrets
while collecting logs and expect additional log-writing work as a known
overhead of this experimental build.

## Build

Requirements: `clang`, `lld-link`, `llvm-objdump`, Python 3 on Linux/WSL, an
ARM64 WDK 26100 header tree, and ARM64 `.lib` files for `wdfdriverentry.lib`,
`wdfldr.lib`, `vhfkm.lib`, `ntoskrnl.lib`, `hal.lib`,
`bufferoverflowfastfailk.lib`, `libcntpr.lib`. Proprietary Microsoft binaries
are not committed.

```bash
# from the repository root
export WDK_ROOT=/path/to/wdk-26100/c           # directory containing Include/
export LIBDIR=/path/to/arm64-km-libs            # directory containing the .lib files above
bash drivers/tb710pogo/build.sh
# optional: run host C/Python tests, descriptor/source contracts and PE checks
bash drivers/tb710pogo/tests/run_tests.sh
```

The build script defaults `LIBDIR` to `drivers/wdk-arm64/lib` and
`WDK_ROOT` to `woa-drivers/wdk-26100/c`; neither is shipped here, so set both
for a fresh checkout. Outputs go to the ignored `out/` directory. The host
tests validate pure report builders, button debounce, descriptor shape,
strict-FIFO ordering contracts and deterministic scheduling models; they do
not load the kernel driver or prove hardware behavior.

## Test-signing package / install on TB710FU

After building, `powershell -ExecutionPolicy Bypass -File pack_pogo.ps1` creates
a local package from `out/tb710pogo.sys`, the INF, installer scripts and this
README. Installing is **administrator-only and test-signing only**; it is not a
production-signed driver:

1. verify embedded SHA-256 hashes;
2. use or create the local `CN=TB710FU-WOA-TestSign` code-signing test cert,
   sign `tb710pogo.sys`, create/sign `tb710pogo.cat`;
3. stage the driver, create/bind `ROOT\TB710POGO`, and report the HID child and
   service state.

The supplied scripts never flash partitions or change the power tree. The T5
`boot_a` with the PM8550B regulators enabled is a separate prerequisite.
Read and review the scripts before running them; do not use this experimental
package on a device you cannot recover.

## Known issues and unfinished work

- **Click latency:** right-click/two-finger tap and physical-button click
  latency have been measured around 200 ms; raw physical down→PTP dispatch is
  much shorter (~31 ms with 30 ms debounce). The latency appears to be in the
  Windows PTP host/desktop response layer; keeping `TapAndDrag` enabled adds
  latency to left clicks. This contribution does not disable or modify system
  gestures/settings. v1.0.0.18 tests whether suppressing the empty count-0
  follow-up removal affects that latency; its result is not yet available.
- **Unresolved diagnostics:** earlier logs also recorded a rare ghost release
  and a Tip0 coordinate-retention anomaly. They are not fixed by the descriptor
  geometry change or by v1.0.0.18 and require separate follow-up.
- PTP feature GET lengths/Device Capabilities layout/Button Type alternatives
  and possible active-only/retained-Tip0 variants remain future experiments;
  they are intentionally not merged here.
- No GPIO137 wake IRQ, PM8550B/RPMh/SPMI power ownership, firmware update
  command, QUP DMA or interrupt-driven RX; receive is polled via the current
  worker/UART path. Deep-sleep/wake behavior and long-duration stability are
  not validated.
- Only ARM64 Windows test-signing is supported; no production signature,
  WHQL certification or vendor endorsement is implied.

## Provenance / attribution

This is an original, independently written adaptation for the TB710FU Pogo
keyboard/touchpad. Protocol and behavior were informed by the project's
existing Linux/Arch port, the repo's `tb710touch` PTP conventions, general PTP
usage references (including Microsoft's HID usage documentation) and
contributor-provided hardware experiments. OnePlus Pogo firmware/driver files
are not included. The directory is provided under the repository's MIT license;
see the top-level `LICENSE` and the AI-generated disclosure in
[`AI_GENERATED.md`](AI_GENERATED.md).
