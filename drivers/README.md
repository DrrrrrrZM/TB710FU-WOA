# TB710FU Windows 11 ARM64 Drivers

All kernel-mode and user-mode drivers are cross-compiled on Linux x86_64 with
`clang` (`--target=aarch64-pc-windows-msvc`) + `lld-link` (plus `llvm-mingw`
for user-mode helpers and Mesa).

> **Path note**: Legacy `build.sh` scripts retain original local workspace
> defaults (such as `WDK_ROOT` or `../wdk-arm64/lib`). Override environment
> variables or adjust paths to match your local checkout.

## Prerequisites

1. **Generate import `.lib` stubs** (needed by freestanding WDM drivers):
   ```bash
   ./drivers/wdk-defs/gen_libs.sh drivers/wdk-arm64/lib
   ```
2. **WDK 26100 headers/libs** (needed by `tb710gpu`, `tb710iris`, `tb710cam`,
   `tb710sensors`, `tb710face`): install Windows 11 WDK 10.0.26100 and set
   `WDK_ROOT=/path/to/wdk-26100/c`.
3. **Device-extracted firmware & external assets** (excluded from git):
   - **`tb710touch`**: extract `novatek_nt36532_fw.bin` from your own tablet and
     run `python3 drivers/tb710touch/gen_nvt_fw_blob.py /path/to/novatek_nt36532_fw.bin`
     to generate `drivers/tb710touch/nvt_fw_blob.h` before building.
   - **`tb710gpu`**: copy `gen70900_sqe.fw`, `gen70900_zap.mbn`, `gmu_gen70900.bin`
     from your device; pair with SharkyWoA D3D11/D3D12/OpenGL/Vulkan UMDs.
   - **`tb710iris`**: clone [SharkyWoA/QcomIris](https://github.com/SharkyWoA/QcomIris)
     (`4e40ea7c817b`) and supply your own `vpu33_4v.mbn`.
   - **`mesa-wddm`**: apply [SharkyWoA/Adreno740-UMD-Mesa](https://github.com/SharkyWoA/Adreno740-UMD-Mesa)
     (`5a9b8c1ce457`) to Mesa (`3b45ed48e81f`), then apply
     `drivers/mesa-wddm/fd_wddm_gpu_util.patch` for Task Manager GPU utilization reporting.
   - **`tb710wcn`**: obtain Qualcomm WCN7850 `qcwlanhmt8380` driver/firmware and
     patch locally with `drivers/tb710wcn/patch_qcwlan.py`.
   - **`tb710bt`**: supply `hmtbtfw20.tlv` and `hmtnv20.*` (optional `bd_addr.bin`
     from your own `persist` partition).
   - **`tb710sensors`**: extract the ADSP SSC `sensors/` registry/config tree
     from your own `persist` + `vendor` partitions to `C:\TB710_DRIVERS\tb710sensors\fs\`.
   - **`tb710face`**: download `face_detection_yunet_2023mar.onnx` and
     `face_recognition_sface_2021dec.onnx` from
     [OpenCV Zoo](https://github.com/opencv/opencv_zoo).

## Driver Catalog

| Directory | Latest INF / Ver | License | Description |
| --- | --- | --- | --- |
| `tb710gpu/` | `1.0.16.7` | AGPL-3.0 | Adreno 750 WDDM KMD (30–144 Hz 5-step refresh, 12-bit smooth dimming, 231–903 MHz prop45 scheduler, TouchBoost, GPU util fence tracking) |
| `mesa-wddm/` | Mesa 27.0 | AGPL-3.0 / MIT | Turnip Vulkan WDDM GPU utilization patch + ARM64X/x86 cross-build configs & shims |
| `tb710iris/` | `2.6.4.0` | AGPL-3.0 | SM8650 Iris VPU 3.3 VideoCC + hardware decode/encode KMD overlay + host tests |
| `tb710audio/` | `1.1.1.0` | MIT / AGPL-3.0 | 4× AW88461 TDM speakers + WCD9395 SoundWire dual microphones (PortCls WaveRT) |
| `tb710batt/` | `1.0.0.15` | MIT | Sole ADSP GLINK 4-channel hub (PMIC battery, audio GPR, IPCRTR IMU, FastRPC) + USB-C Host fix |
| `tb710bt/` | `1.0.0.9` | MIT | WCN7850 GENI UART14 3.2 Mbaud BTHX filter driver with async FW download |
| `tb710wcn/` | `1.0.0.3` | MIT | WCN7850 GICv3-MBI PCIe Wi-Fi interrupt bridge + `patch_qcwlan.py` |
| `tb710touch/` | `1.0.0.5` | MIT | Novatek NT36532 touch/stylus HID minidriver (120/144 Hz sync, AC/DC anti-noise, TouchBoost) |
| `tb710pogo/` | `1.0.0.18` | MIT | Experimental AI-generated root KMDF+VHF virtual HID for original Pogo keyboard + 4-contact Precision Touchpad; QUP1 SE7 UART, 125 Hz PTP scheduler, 546-byte descriptor. Needs independent review/validation; click latency under investigation. |
| `tb710sensors/` | `2.0.0.11` | MIT | ADSP FastRPC SSC HID sensors (ALS auto-brightness, 3D accel/auto-rotate, 3D gyro) + PS tools |
| `tb710cam/` | `1.0.8.0` | MIT | SM8650 CAMSS AVStream triple-camera driver (OV13B10 + GC13A2 + GC02M1 + software ISP) |
| `tb710face/` | — | MIT | Offline face unlock Credential Provider DLL & LocalSystem service |
| `tb710pep/` | `1.2.1` | MIT | Native Windows FxPPM PEP (4 EPSS CPU domains + L3 + TSENS + TouchBoost) & `tb710boost.exe` |
| `tb710cpu/` | `1.2.0` | MIT | Legacy CPU/L3/RPMh DDR frequency driver (superseded by `tb710pep` for CPU) |
| `tb710bl/` | — | MIT | Dual SY7758 backlight controller driver |
| `tb710keys/` | `1.0.0.7` | MIT | SPMI Observer dual-instance HID power/volume keys + S0ix wake IRQ + phantom-key fix |
| `tb710lid/` | `1.0.0.3` | MIT | Flip-cover hall sensor (TLMM GPIO66) native Windows lid switch (`GUID_DEVICE_SYS_BUTTON`) |
| `tb710gpuprobe/` | — | MIT | Early Adreno 750 MMIO/SMMU bring-up probe driver |
| `pep-toolchain/` | — | MIT | Clang-cl cross-build shim for `NikkaGames/QualcommPEP` |
| `win-ssh/` | — | MIT | Optional Windows OpenSSH Server setup helper (add your own SSH public keys before use) |
