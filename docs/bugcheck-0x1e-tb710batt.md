# TB710FU WoA 黑屏 `KMODE_EXCEPTION_NOT_HANDLED (0x1E)` 诊断修复报告

- 日期：2026-12-11
- 设备：Lenovo TB710FU，Windows 11 Pro ARM64 Build 26300，`<tablet-win11-ip>`（SSH Administrator）
- 结论：根因是 `tb710batt.sys` 非阻塞试锁把 `STATUS_TIMEOUT` 误判为成功，未持锁线程非法释放 `KMUTEX`；2 行修复后重编部署，重启验证通过。

## 1. 故障现象

当天共 5 次黑屏重启，WER 1001 记录的错误码与参数完全一致：

| 时间 | BugCheck | 参数 1 | 参数 2 | Minidump |
|---|---|---|---|---|
| 08:06 | 0x1E | `0xFFFFFFFFC0000046` | `ntoskrnl.exe+0x2fee74` | `121126-11250-01.dmp` |
| 08:46 | 0x1E | 同上 | 同上 | `121126-11468-01.dmp` |
| 11:20 | 0x1E | 同上 | 同上 | `121126-11484-01.dmp` |
| 11:47 | 0x1E | 同上 | 同上 | `121126-11359-01.dmp` |
| 12:22 | 0x1E | 同上 | 同上 | `121126-11687-01.dmp` |

`0xC0000046 = STATUS_MUTANT_NOT_OWNED`：线程释放了并非自己持有的 mutant/mutex。

## 2. 诊断依据

### 2.1 Minidump 调用栈（ARM64 FP chain）

两份转储均由 PAGEDU64 triage dump 手工解析（模块表、CONTEXT、FP 链）：

- `121126-11359-01.dmp`：`ntoskrnl.exe+0x2fee74` ← `tb710batt.sys+0x343c` ← `tb710batt.sys+0xa72c`（battery worker 轮询线程）
- `121126-11687-01.dmp`：`ntoskrnl.exe+0x2fee74` ← `tb710batt.sys+0x343c` ← `tb710sensors.sys+0x28c8`（传感器驱动调用 `TB710_IOCTL_IMU_SNAPSHOT`）

两条路径汇聚到 `tb710batt.sys+0x343c`，说明是共享的锁释放点，而非某个上层调用方单独出错。

### 2.2 反汇编实锤

`llvm-objdump -d tb710batt.sys`（ImageBase `0x140000000`）：

```
140003434: add  x0, x19, x9        ; x9 = 0x1f0c → &Ext->IpcTxMutex
140003438: blr  x8                 ; KeReleaseMutex
14000343c: ldp  x27, x28, [sp,#0x150]   ← 崩溃返回地址
```

### 2.3 代码根因

[work/woa-drivers/tb710batt/tb710batt.c](woa-drivers/tb710batt/tb710batt.c)：

```c
// GlinkIpcrtrDrainTx, line 1438 (原)
LARGE_INTEGER noWait;
noWait.QuadPart = 0;
if (!NT_SUCCESS(KeWaitForSingleObject(&Ext->IpcTxMutex, Executive, KernelMode, FALSE, &noWait))) {
    return;
}
...
KeReleaseMutex(&Ext->IpcTxMutex, FALSE);   // line 1458
```

`noWait = 0` 的语义是**非阻塞试锁**：锁被占用时返回 `STATUS_TIMEOUT (0x00000102)`。而 `STATUS_TIMEOUT` 是“success”类状态，`NT_SUCCESS()` 返回 `TRUE`，取反后为 `FALSE`，于是未拿到锁的线程不会返回，径直执行到第 1458 行释放不属于自己的互斥锁 → `0xC0000046` → `0x1E`。

同源隐患：[tb710batt.c:1762-1763](woa-drivers/tb710batt/tb710batt.c) 的 `GprSendAndWait` 对 `Ext->GprMutex` 用同样的 `!NT_SUCCESS(st)` 判断，一并修复。全量 grep `work/woa-drivers/` 下所有 `KeWaitForSingleObject` 调用：其余持锁点均为 `Timeout = NULL` 阻塞等待或已有正确的 `!= STATUS_SUCCESS` 判断，无同类问题。

### 2.4 附带发现

- 06:24 / 06:57 另有两次 `0xA0 (INTERNAL_POWER_ERROR, 0xbeef, ...)`，与本次 `0x1E` 无关，未处理。
- `fsutil dirty query C:` 显示 Dirty，System 日志多次 `Ntfs 55`（连续硬崩溃的次生文件系统损坏）。

## 3. 修复方案（最小必要改动）

```diff
-    if (!NT_SUCCESS(KeWaitForSingleObject(&Ext->IpcTxMutex, Executive, KernelMode, FALSE, &noWait))) {
+    if (KeWaitForSingleObject(&Ext->IpcTxMutex, Executive, KernelMode, FALSE, &noWait) != STATUS_SUCCESS) {
         return;
     }

     NTSTATUS st = KeWaitForSingleObject(&Ext->GprMutex, Executive, KernelMode, FALSE, &noWait);
-    if (!NT_SUCCESS(st)) return STATUS_DEVICE_BUSY;
+    if (st != STATUS_SUCCESS) return STATUS_DEVICE_BUSY;
```

同时把 [tb710batt.inf](woa-drivers/tb710batt/tb710batt.inf) 的 `DriverVer` 从 `1.0.0.13` 递增到 `1.0.0.14`：同版本时 `UpdateDriverForPlugAndPlayDevicesW` 会复用已安装的 `oem.inf`，新二进制不会落盘（首次部署时实测到该现象）。

回滚：用 `C:\Windows\System32\drivers\tb710batt.sys.bak-20261211` 覆盖回 `C:\Windows\System32\drivers\tb710batt.sys` 并重启；源码还原上述 2 行即可。

## 4. 实施步骤

1. 修改源码 2 处，递增 INF 版本，执行 `work/woa-drivers/tb710batt/build.sh` 重编，新 `.sys` SHA256 `f04500a9…58a9ed4`（签名后落盘为 `4A877E5A…314F24`）。
2. 同步到 `out-woa/tb710fu-woa-uefi-20261211/drivers/tb710batt/`（`.sys` + `.inf`）。
3. 平板侧备份旧驱动（SHA256 `E37D900A…D91FB`）为 `tb710batt.sys.bak-20261211`。
4. 上传 `tb710batt.sys` / `.inf` / `install_batt.ps1` 到 `C:\Windows\Temp\tb710batt-fix\`，运行 `install_batt.ps1`：测试签名有效，`oem56.inf`，`UpdateDriverForPlugAndPlayDevicesW: ok=True reboot=True`。
5. `chkdsk C: /scan`：在线修复部分目录索引，但发现 `ntbtlog.txt` 与 `MicrosoftEdgeUpdate.log` 簇交叉等需离线修复，预约 `chkdsk C: /spotfix` 并重启。
6. 首次重启后平板引导进入 Linux（Qualcomm MAC `00:03:7f:23:09:90` / `<tablet-arch-ip>`），用户手动切回 Windows 后完成验证。

## 5. 验证结果（开机时间 2026-12-11 13:58:02）

- **驱动版本**：PnP 绑定 `Lenovo TB710FU Battery (ADSP GLINK)` `1.0.0.14` / `oem56.inf`；落盘文件 SHA256 `4A877E5A…314F24`，时间 `12:48:45`。
- **服务状态**：`tb710batt`、`tb710sensors`、`tb710audio` 均 `Running / OK`；电池、加速度计、陀螺仪、ALS、方向传感器 PnP 状态均 `OK`。
- **功能数据**：`Win32_Battery` 回报 `100%` / `4389 mV` / `Status=OK`；`tb710batt.log` 中 GLINK IPCRTR 与 fastrpc 通道正常握手，`[IMU] mask=0x7F`（Accel/Gyro/ALS 实测值），采样持续更新至 `SAMPLE #22`。
- **崩溃**：无新增 Minidump，无新的 `WER 1001` / `Kernel-Power 41` / `Ntfs 55` 事件。
- **已知无害显示差异**：日志首行仍打印 `v1.0.0.13`，因为只递增了 INF 版本号、未改二进制内硬编码字符串；不影响功能，不为它重新签名部署。

## 6. 遗留项

1. **`C:` 卷仍为 Dirty**：`chkdsk /spotfix` 未在本次开机完成清标（Application 日志无 Wininit 执行记录）。`chkdsk /scan` 报告的离线错误包括 `ntbtlog.txt` 与 `MicrosoftEdgeUpdate.log` 共用簇 `0x10155af`、若干 Security Health / Edge WebView 缓存文件结构损坏。建议后续确认 `chkntfs C:`，预约 `chkdsk C: /f` 并重启离线修复（需用户确认）。
2. **`0xA0` 两次崩溃**未分析（参数 `beef/8003/c4000001/fffffffe`，疑似电源相关），与本次 `0x1E` 无关。
3. **未做长时间并发压力测试**：当前仅验证开机后约 1.5 分钟无崩溃；触发条件是 `tb710batt` worker 与 `tb710sensors` IOCTL 并发争锁，建议观察一天确认不再复现。

---

跳过项：未解析更早 3 份 `0x1E` 转储（WER 已确认同一错误码与偏移）、未分析 `0xA0` 转储、未清理 `C:\Windows\Temp\tb710batt-fix`。风险：在 `chkdsk /f` 完成前 `C:` 卷带脏标记，频繁异常断电会加重文件系统损坏；若新驱动异常可用 `.bak-20261211` 回滚。
