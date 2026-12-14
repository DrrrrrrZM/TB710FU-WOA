#Requires -Version 5.1
param(
    [switch]$NoPrompt,
    [switch]$VerifyOnly,
    [switch]$Rollback
)
$ErrorActionPreference = 'Stop'

try { & "$env:SystemRoot\System32\chcp.com" 65001 | Out-Null } catch {}
[Console]::InputEncoding  = [System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding           = [System.Text.UTF8Encoding]::new($false)

# 仅安装/回滚需要管理员权限；-VerifyOnly 可直接运行
if (-not $VerifyOnly) {
    $id = [Security.Principal.WindowsIdentity]::GetCurrent()
    $pr = New-Object Security.Principal.WindowsPrincipal($id)
    if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        Write-Host '需要管理员权限，正在请求 UAC 提权...' -ForegroundColor Yellow
        $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
        if ($NoPrompt) { $argList += '-NoPrompt' }
        if ($Rollback) { $argList += '-Rollback' }
        $p = Start-Process -FilePath 'powershell.exe' -ArgumentList $argList -Verb RunAs -PassThru -Wait
        exit $p.ExitCode
    }
}

$Src        = $PSScriptRoot
$BackupRoot = 'C:\ProgramData\TB710FU_Patches\gpu_touch_iris_20261213\backup'
$StateFile  = Join-Path $BackupRoot 'state_backup.json'
$DiagPath   = Join-Path ([Environment]::GetFolderPath('Desktop')) 'TB710FU_GPU_Iris_Diag.txt'
$DiagLines  = New-Object System.Collections.Generic.List[string]

function Log([string]$Msg, [string]$Color = 'White') {
    $line = "[$(Get-Date -Format 'HH:mm:ss')] $Msg"
    $DiagLines.Add($line)
    Write-Host $Msg -ForegroundColor $Color
}

function Run-Native([string]$Exe, [string[]]$ArgsList) {
    $oldEap = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = (& $Exe @ArgsList 2>&1 | Out-String)
        return [pscustomobject]@{ Code = $LASTEXITCODE; Out = $out.Trim() }
    } finally {
        $ErrorActionPreference = $oldEap
    }
}

if (-not ('TbGpuIrisNative' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class TbGpuIrisNative {
    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVINFO_DATA {
        public uint cbSize;
        public Guid ClassGuid;
        public uint DevInst;
        public IntPtr Reserved;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct MFT_REGISTER_TYPE_INFO {
        public Guid guidMajorType;
        public Guid guidSubtype;
    }

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid ClassGuid, IntPtr hwndParent);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool SetupDiCreateDeviceInfoW(
        IntPtr DeviceInfoSet, string DeviceName, ref Guid ClassGuid,
        string DeviceDescription, IntPtr hwndParent, uint CreationFlags,
        ref SP_DEVINFO_DATA DeviceInfoData);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool SetupDiSetDeviceRegistryPropertyW(
        IntPtr DeviceInfoSet, ref SP_DEVINFO_DATA DeviceInfoData,
        uint Property, byte[] PropertyBuffer, uint PropertyBufferSize);

    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiCallClassInstaller(
        uint InstallFunction, IntPtr DeviceInfoSet, ref SP_DEVINFO_DATA DeviceInfoData);

    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiDestroyDeviceInfoList(IntPtr DeviceInfoSet);

    [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool UpdateDriverForPlugAndPlayDevicesW(
        IntPtr hwndParent, string HardwareId, string FullInfPath,
        uint InstallFlags, out bool bRebootRequired);

    [DllImport("user32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr SendMessageTimeoutW(
        IntPtr hWnd, uint Msg, UIntPtr wParam, string lParam,
        uint fuFlags, uint uTimeout, out UIntPtr lpdwResult);

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr CreateFileW(
        string lpFileName, uint dwDesiredAccess, uint dwShareMode,
        IntPtr lpSecurityAttributes, uint dwCreationDisposition,
        uint dwFlagsAndAttributes, IntPtr hTemplateFile);

    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool DeviceIoControl(
        IntPtr hDevice, uint dwIoControlCode, byte[] lpInBuffer, int nInBufferSize,
        byte[] lpOutBuffer, int nOutBufferSize, out uint lpBytesReturned, IntPtr lpOverlapped);

    [DllImport("kernel32.dll", SetLastError = true)]
    public static extern bool CloseHandle(IntPtr hObject);

    [DllImport("d3d11.dll")]
    private static extern int D3D11CreateDevice(
        IntPtr pAdapter, int DriverType, IntPtr Software, uint Flags,
        uint[] pFeatureLevels, uint FeatureLevels, uint SDKVersion,
        out IntPtr ppDevice, out uint pFeatureLevel, out IntPtr ppImmediateContext);

    [DllImport("mfplat.dll")]
    private static extern int MFStartup(uint Version, uint dwFlags);

    [DllImport("mfplat.dll")]
    private static extern int MFShutdown();

    [DllImport("mfplat.dll")]
    private static extern int MFTEnumEx(
        Guid guidCategory, uint Flags, ref MFT_REGISTER_TYPE_INFO pInputType,
        IntPtr pOutputType, out IntPtr pppMFTActivate, out uint pcMFTActivate);

    [DllImport("ole32.dll")]
    private static extern int CoInitializeEx(IntPtr pvReserved, uint dwCoInit);

    [DllImport("ole32.dll")]
    private static extern void CoTaskMemFree(IntPtr pv);

    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    private delegate int QueryInterfaceDel(IntPtr self, ref Guid iid, out IntPtr ppv);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    private delegate uint ReleaseDel(IntPtr self);
    [UnmanagedFunctionPointer(CallingConvention.StdCall)]
    private delegate uint GetProfileCountDel(IntPtr self);

    private static IntPtr Vt(IntPtr obj, int index) {
        return Marshal.ReadIntPtr(Marshal.ReadIntPtr(obj), index * IntPtr.Size);
    }

    public static void BroadcastEnvironment() {
        UIntPtr res;
        SendMessageTimeoutW(new IntPtr(0xFFFF), 0x001A, UIntPtr.Zero, "Environment", 0x0002, 2000, out res);
    }

    public static string ProbeD3D11AndMft() {
        IntPtr dev = IntPtr.Zero, ctx = IntPtr.Zero;
        uint fl = 0;
        uint[] fls = new uint[] { 0xB100, 0xB000 };
        int hr = D3D11CreateDevice(IntPtr.Zero, 1, IntPtr.Zero, 0x820, fls, 2, 7, out dev, out fl, out ctx);
        uint pcnt = 0;
        if (hr == 0 && dev != IntPtr.Zero) {
            Guid iidV = new Guid("10EC4D5B-975A-4689-B9E4-D0AAC30FE333");
            IntPtr vdev = IntPtr.Zero;
            if (((QueryInterfaceDel)Marshal.GetDelegateForFunctionPointer(Vt(dev, 0), typeof(QueryInterfaceDel)))(dev, ref iidV, out vdev) == 0 && vdev != IntPtr.Zero) {
                pcnt = ((GetProfileCountDel)Marshal.GetDelegateForFunctionPointer(Vt(vdev, 11), typeof(GetProfileCountDel)))(vdev);
                ((ReleaseDel)Marshal.GetDelegateForFunctionPointer(Vt(vdev, 2), typeof(ReleaseDel)))(vdev);
            }
            if (ctx != IntPtr.Zero) ((ReleaseDel)Marshal.GetDelegateForFunctionPointer(Vt(ctx, 2), typeof(ReleaseDel)))(ctx);
            ((ReleaseDel)Marshal.GetDelegateForFunctionPointer(Vt(dev, 2), typeof(ReleaseDel)))(dev);
        }

        CoInitializeEx(IntPtr.Zero, 0);
        int mfHr = MFStartup(0x00020070, 0);
        Guid cat = new Guid("D6C02D4B-6833-45B4-971A-05A4B04BAB91");
        Guid vid = new Guid("73646976-0000-0010-8000-00AA00389B71");
        string[] names = new string[] { "H264", "HEVC", "VP9", "AV1" };
        Guid[] subs = new Guid[] {
            new Guid("34363248-0000-0010-8000-00AA00389B71"),
            new Guid("43564548-0000-0010-8000-00AA00389B71"),
            new Guid("30395056-0000-0010-8000-00AA00389B71"),
            new Guid("31305641-0000-0010-8000-00AA00389B71")
        };
        string mftStr = "";
        for (int i = 0; i < 4; i++) {
            MFT_REGISTER_TYPE_INFO rti = new MFT_REGISTER_TYPE_INFO { guidMajorType = vid, guidSubtype = subs[i] };
            IntPtr acts = IntPtr.Zero;
            uint cnt = 0;
            int ehr = MFTEnumEx(cat, 0x3F, ref rti, IntPtr.Zero, out acts, out cnt);
            if (ehr == 0 && acts != IntPtr.Zero) {
                for (uint j = 0; j < cnt; j++) {
                    IntPtr a = Marshal.ReadIntPtr(acts, (int)(j * IntPtr.Size));
                    if (a != IntPtr.Zero) ((ReleaseDel)Marshal.GetDelegateForFunctionPointer(Vt(a, 2), typeof(ReleaseDel)))(a);
                }
                CoTaskMemFree(acts);
            }
            if (i > 0) mftStr += " ";
            mftStr += string.Format("{0}={1}", names[i], cnt);
        }
        if (mfHr == 0) MFShutdown();
        return string.Format("D3D11_HR=0x{0:X8} D3D11VA_Profiles={1} MFT({2})", hr, pcnt, mftStr);
    }
}
'@
}

function Test-HasSidRx([string]$FilePath, [string]$SidValue) {
    try {
        $acl = Get-Acl -LiteralPath $FilePath
        foreach ($rule in $acl.Access) {
            if ($rule.AccessControlType -ne [Security.AccessControl.AccessControlType]::Allow) { continue }
            if (($rule.FileSystemRights -band [Security.AccessControl.FileSystemRights]::ReadAndExecute) -ne [Security.AccessControl.FileSystemRights]::ReadAndExecute) { continue }
            $sid = $null
            try { $sid = $rule.IdentityReference.Translate([Security.Principal.SecurityIdentifier]).Value } catch {}
            if ($sid -eq $SidValue) { return $true }
        }
    } catch {}
    return $false
}

function Ensure-AppContainerRx([string]$FilePath) {
    if (-not (Test-Path -LiteralPath $FilePath)) { return }
    if ((Test-HasSidRx $FilePath 'S-1-15-2-1') -and (Test-HasSidRx $FilePath 'S-1-15-2-2')) { return }
    $r = Run-Native 'icacls.exe' @($FilePath, '/grant', '*S-1-15-2-1:(RX)', '/grant', '*S-1-15-2-2:(RX)', '/Q')
    if ($r.Code -eq 0) { return }
    $t = Run-Native 'takeown.exe' @('/f', $FilePath, '/a')
    if ($t.Code -eq 0) {
        $r2 = Run-Native 'icacls.exe' @($FilePath, '/grant', '*S-1-15-2-1:(RX)', '/grant', '*S-1-15-2-2:(RX)', '/Q')
        $null = Run-Native 'icacls.exe' @($FilePath, '/setowner', 'NT SERVICE\TrustedInstaller', '/Q')
        if ($r2.Code -eq 0) { return }
    }
    Log "  [警告] 无法修改 $FilePath ACL (rc=$($r.Code))，已跳过。" 'Yellow'
}

function Get-FirefoxInstallDirs {
    $dirs = New-Object System.Collections.Generic.List[string]
    foreach ($cand in @('C:\Program Files\Mozilla Firefox', 'C:\Program Files (x86)\Mozilla Firefox')) {
        if ((Test-Path -LiteralPath (Join-Path $cand 'firefox.exe')) -and (-not $dirs.Contains($cand))) {
            $dirs.Add($cand)
        }
    }
    foreach ($rk in @('HKLM:\SOFTWARE\Mozilla\Mozilla Firefox', 'HKLM:\SOFTWARE\WOW6432Node\Mozilla\Mozilla Firefox')) {
        if (Test-Path $rk) {
            Get-ChildItem -Path $rk -ErrorAction SilentlyContinue | ForEach-Object {
                $main = Join-Path $_.PSPath 'Main'
                if (Test-Path $main) {
                    $d = (Get-ItemProperty -Path $main -Name 'Install Directory' -ErrorAction SilentlyContinue).'Install Directory'
                    if ($d -and (Test-Path -LiteralPath (Join-Path $d 'firefox.exe')) -and (-not $dirs.Contains($d))) {
                        $dirs.Add($d)
                    }
                }
            }
        }
    }
    return $dirs
}

function Get-PnpDriverInfo([string]$Pattern) {
    $dev = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
        ($_.InstanceId -like $Pattern) -or ($_.HardwareID -contains $Pattern)
    } | Select-Object -First 1
    if (-not $dev) { return $null }
    $inf = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName 'DEVPKEY_Device_DriverInfPath' -ErrorAction SilentlyContinue).Data
    $ver = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName 'DEVPKEY_Device_DriverVersion' -ErrorAction SilentlyContinue).Data
    return [pscustomobject]@{
        Name       = $dev.FriendlyName
        Status     = $dev.Status
        InstanceId = $dev.InstanceId
        Inf        = $inf
        Version    = $ver
    }
}

function Ensure-TestSignCert {
    $certName = 'CN=TB710FU-WOA-TestSign'
    $cert = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue | Where-Object { $_.Subject -eq $certName -and $_.HasPrivateKey } | Select-Object -First 1
    if (-not $cert) {
        $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $certName `
            -CertStoreLocation Cert:\LocalMachine\My -KeyUsage DigitalSignature -KeyExportPolicy Exportable `
            -NotAfter (Get-Date).AddYears(10)
    }
    if (-not $env:TEMP -or -not (Test-Path $env:TEMP)) { $env:TEMP = 'C:\Windows\Temp' }
    $cerPath = Join-Path $env:TEMP 'tb710fu_testsign.cer'
    [System.IO.File]::WriteAllBytes($cerPath, $cert.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
    foreach ($storeName in @('Root', 'TrustedPublisher')) {
        $exists = Get-ChildItem "Cert:\LocalMachine\$storeName" -ErrorAction SilentlyContinue | Where-Object { $_.Thumbprint -eq $cert.Thumbprint }
        if (-not $exists) {
            $r = Run-Native 'certutil.exe' @('-addstore', '-f', $storeName, $cerPath)
            if ($r.Code -ne 0) {
                $st = New-Object System.Security.Cryptography.X509Certificates.X509Store($storeName, 'LocalMachine')
                $st.Open([System.Security.Cryptography.X509Certificates.OpenFlags]::ReadWrite)
                $st.Add($cert)
                $st.Close()
            }
        }
    }
    Remove-Item -LiteralPath $cerPath -Force -ErrorAction SilentlyContinue
    return $cert
}

function Find-UnchangedUmd([string]$FileName, [bool]$Is32Bit) {
    $sysDir = if ($Is32Bit) { 'C:\Windows\SysWOW64' } else { 'C:\Windows\System32' }
    $cands = New-Object System.Collections.Generic.List[string]
    $cands.Add((Join-Path $sysDir $FileName))
    $cands.Add((Join-Path 'C:\TB710_DRIVERS\Adreno750\driver' $FileName))
    Get-ChildItem 'C:\Windows\System32\DriverStore\FileRepository' -Directory -Filter 'adreno750.inf*' -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTime -Descending | ForEach-Object {
            $cands.Add((Join-Path $_.FullName $FileName))
        }
    foreach ($p in $cands) {
        if (Test-Path -LiteralPath $p) { return $p }
    }
    return $null
}

function Invoke-HwDecVerify {
    Log '=== TB710FU 硬件视频解码与驱动状态自检 ===' 'Cyan'
    $allOk = $true

    # 1. PnP 驱动版本与状态
    foreach ($item in @(
        @{ Label = 'Adreno 750 GPU';   Pat = 'ACPI\QCOM0750*'; WantVer = '1.0.14.0' },
        @{ Label = 'NT36532 Touch';    Pat = 'ACPI\NVT36532*'; WantVer = '1.0.0.3'  },
        @{ Label = 'QcomIris VPU 3.3'; Pat = 'ROOT\QCOMIRIS';  WantVer = '2.6.4.0'  }
    )) {
        $info = Get-PnpDriverInfo $item.Pat
        if (-not $info -and $item.Pat -eq 'ROOT\QCOMIRIS') {
            $info = Get-PnpDriverInfo 'ACPI\TB710VPU*'
        }
        if ($info) {
            $ok = ($info.Status -eq 'OK' -and $info.Version -eq $item.WantVer)
            if ($ok) {
                $col = 'Green'
            } else {
                $col = 'Yellow'
                $allOk = $false
            }
            Log ("  [驱动] {0,-18} Status={1,-6} Ver={2,-10} Inf={3} ({4})" -f $item.Label, $info.Status, $info.Version, $info.Inf, $info.InstanceId) $col
        } else {
            $allOk = $false
            Log ("  [驱动] {0,-18} 未找到设备" -f $item.Label) 'Red'
        }
    }

    # 2. 全局环境变量
    foreach ($ev in @('ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE', 'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA', 'ADRENO_D3D11_VIDEO_ZC', 'MOZ_GFX_SPOOF_DRIVER_VERSION')) {
        $val = [Environment]::GetEnvironmentVariable($ev, 'Machine')
        if ($null -ne $val) {
            $col = 'Green'
        } else {
            $col = 'Yellow'
            $allOk = $false
        }
        Log ("  [环境] {0} = {1}" -f $ev, $(if ($null -eq $val) { '(未设置)' } else { $val })) $col
    }

    # 3. \\.\QcomIris 设备访问与 1 帧 H.264 真机硬解测试
    $h = [TbGpuIrisNative]::CreateFileW('\\.\QcomIris', [uint32]3221225472, 3, [IntPtr]::Zero, 3, 0x80, [IntPtr]::Zero)
    if ($h -ne [IntPtr](-1)) {
        try {
            $infoBuf = New-Object byte[] 192
            [uint32]$ret = 0
            $okInfo = [TbGpuIrisNative]::DeviceIoControl($h, 0x00222000, $null, 0, $infoBuf, $infoBuf.Length, [ref]$ret, [IntPtr]::Zero)
            $state  = [BitConverter]::ToUInt32($infoBuf, 4)
            $irqs   = [BitConverter]::ToUInt32($infoBuf, 24)
            $fwrc   = [BitConverter]::ToInt32($infoBuf, 36)
            $initrc = [BitConverter]::ToInt32($infoBuf, 56)
            $ver    = [Text.Encoding]::ASCII.GetString($infoBuf, 64, 128).TrimEnd([char]0)
            Log ("  [Iris] GET_INFO ok={0} state={1} init_rc={2} fw_rc={3} irqs={4} ver=[{5}]" -f $okInfo, $state, $initrc, $fwrc, $irqs, $ver) $(if ($okInfo -and $state -eq 2) { 'Green' } else { 'Yellow' })

            if ($okInfo -and $state -eq 2) {
                $oreq = New-Object byte[] 16
                [Array]::Copy([BitConverter]::GetBytes([uint32]0), 0, $oreq, 0, 4)
                [Array]::Copy([BitConverter]::GetBytes([uint32]128), 0, $oreq, 4, 4)
                [Array]::Copy([BitConverter]::GetBytes([uint32]128), 0, $oreq, 8, 4)
                $oresp = New-Object byte[] 24
                $okOpen = [TbGpuIrisNative]::DeviceIoControl($h, 0x00222004, $oreq, 16, $oresp, 24, [ref]$ret, [IntPtr]::Zero)
                $orc = [BitConverter]::ToInt32($oresp, 0)
                $sh  = [BitConverter]::ToUInt32($oresp, 4)
                if ($okOpen -and $orc -eq 0 -and $sh -gt 0) {
                    $bs = [Convert]::FromBase64String('AAAAAWdCwB7aCBGwEQAAAwABAAADADIPFi6gAAAAAWjODyyAAAABBgX//2zcRem95tlIt5Ys2CDZI+7veDI2NCAtIGNvcmUgMTY1IHIzMjIyIGIzNTYwNWEgLSBILjI2NC9NUEVHLTQgQVZDIGNvZGVjIC0gQ29weWxlZnQgMjAwMy0yMDI1IC0gaHR0cDovL3d3dy52aWRlb2xhbi5vcmcveDI2NC5odG1sIC0gb3B0aW9uczogY2FiYWM9MCByZWY9MSBkZWJsb2NrPTE6MDowIGFuYWx5c2U9MHgxOjB4MTExIG1lPWhleCBzdWJtZT03IHBzeT0xIHBzeV9yZD0xLjAwOjAuMDAgbWl4ZWRfcmVmPTAgbWVfcmFuZ2U9MTYgY2hyb21hX21lPTEgdHJlbGxpcz0xIDh4OGRjdD0wIGNxbT0wIGRlYWR6b25lPTIxLDExIGZhc3RfcHNraXA9MSBjaHJvbWFfcXBfb2Zmc2V0PS0yIHRocmVhZHM9NCBsb29rYWhlYWRfdGhyZWFkcz0xIHNsaWNlZF90aHJlYWRzPTAgbnI9MCBkZWNpbWF0ZT0xIGludGVybGFjZWQ9MCBibHVyYXlfY29tcGF0PTAgY29uc3RyYWluZWRfaW50cmE9MCBiZnJhbWVzPTAgd2VpZ2h0cD0wIGtleWludD0yNTAga2V5aW50X21pbj0yNSBzY2VuZWN1dD0wIGludHJhX3JlZnJlc2g9MCByY19sb29rYWhlYWQ9NDAgcmM9Y3JmIG1idHJlZT0xIGNyZj0yMy4wIHFjb21wPTAuNjAgcXBtaW49MCBxcG1heD02OSBxcHN0ZXA9NCBpcF9yYXRpbz0xLjQwIGFxPTE6MS4wMACAAAABZYiECvEYoAAg1xwABDqjgACGPJycnJycnJ111111111111111111111111111111111111111111111111111111114=')
                    $inb = New-Object byte[] (24 + $bs.Length)
                    [Array]::Copy([BitConverter]::GetBytes([uint32]$sh), 0, $inb, 0, 4)
                    [Array]::Copy([BitConverter]::GetBytes([uint32]1), 0, $inb, 4, 4)
                    [Array]::Copy([BitConverter]::GetBytes([uint64]33333), 0, $inb, 8, 8)
                    [Array]::Copy([BitConverter]::GetBytes([uint32]$bs.Length), 0, $inb, 16, 4)
                    [Array]::Copy($bs, 0, $inb, 24, $bs.Length)
                    $outb = New-Object byte[] 131072
                    $okDec = [TbGpuIrisNative]::DeviceIoControl($h, 0x00222008, $inb, $inb.Length, $outb, $outb.Length, [ref]$ret, [IntPtr]::Zero)
                    $dst = [BitConverter]::ToInt32($outb, 0)
                    $ow  = [BitConverter]::ToUInt32($outb, 4)
                    $oh  = [BitConverter]::ToUInt32($outb, 8)
                    $ob  = [BitConverter]::ToUInt32($outb, 28)
                    $iq  = [BitConverter]::ToUInt32($outb, 44)
                    $creq = New-Object byte[] 8
                    [Array]::Copy([BitConverter]::GetBytes([uint32]$sh), 0, $creq, 0, 4)
                    [void][TbGpuIrisNative]::DeviceIoControl($h, 0x00222010, $creq, 8, $null, 0, [ref]$ret, [IntPtr]::Zero)
                    if ($okDec -and $dst -eq 0 -and $ob -gt 0) {
                        Log ("  [Iris] 硬件解码实测通过: H.264 {0}x{1} NV12 ({2} B, irqs={3})" -f $ow, $oh, $ob, $iq) 'Green'
                    } else {
                        $allOk = $false
                        Log ("  [Iris] 硬件解码实测失败: ok={0} st={1} bytes={2}" -f $okDec, $dst, $ob) 'Red'
                    }
                } else {
                    $allOk = $false
                    Log ("  [Iris] OPEN_SESSION 失败: ok={0} rc={1} handle={2}" -f $okOpen, $orc, $sh) 'Red'
                }
            } else {
                $allOk = $false
            }
        } finally {
            [void][TbGpuIrisNative]::CloseHandle($h)
        }
    } else {
        $allOk = $false
        Log ("  [Iris] 无法打开 \\.\QcomIris (err={0}) — 若刚安装完成，请重启后再自检。" -f [Runtime.InteropServices.Marshal]::GetLastWin32Error()) 'Yellow'
    }

    # 4. D3D11VA 与 Media Foundation MFT 枚举（在当前进程应用 Machine 环境变量后检测）
    foreach ($ev in @('ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE', 'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA', 'ADRENO_D3D11_VIDEO_ZC')) {
        $mv = [Environment]::GetEnvironmentVariable($ev, 'Machine')
        if ($null -ne $mv) { [Environment]::SetEnvironmentVariable($ev, $mv, 'Process') }
    }
    try {
        $probe64 = [TbGpuIrisNative]::ProbeD3D11AndMft()
        if ($probe64 -match 'D3D11VA_Profiles=([1-9]\d*)' -and $probe64 -match 'H264=[1-9]') {
            $col = 'Green'
        } else {
            $col = 'Yellow'
            $allOk = $false
        }
        Log ("  [64位] {0}" -f $probe64) $col
    } catch {
        $allOk = $false
        Log ("  [64位] D3D11VA/MFT 检测异常: $($_.Exception.Message)") 'Yellow'
    }

    # 5. Firefox AutoConfig 状态
    $ffDirs = Get-FirefoxInstallDirs
    if ($ffDirs.Count -eq 0) {
        Log '  [Firefox] 未检测到 Firefox 安装目录' 'Gray'
    } else {
        foreach ($fd in $ffDirs) {
            $hasAuto = (Test-Path -LiteralPath (Join-Path $fd 'defaults\pref\autoconfig.js')) -and (Test-Path -LiteralPath (Join-Path $fd 'firefox.cfg'))
            Log ("  [Firefox] {0} -> AutoConfig={1}" -f $fd, $(if ($hasAuto) { '已配置' } else { '未配置' })) $(if ($hasAuto) { 'Green' } else { 'Yellow' })
        }
    }

    # 6. 最近 QcomIris 内核日志
    if (Test-Path -LiteralPath 'C:\Users\Public\tb710_iris.log') {
        Log '  [日志] C:\Users\Public\tb710_iris.log 最近 8 行:' 'Cyan'
        Get-Content -LiteralPath 'C:\Users\Public\tb710_iris.log' -Tail 8 | ForEach-Object {
            Log ("    " + $_) 'Gray'
        }
    }

    if ($allOk) {
        Log '[OK] 全部硬解与驱动核心项检测通过！' 'Green'
    } else {
        Log '[提示] 部分项尚未就绪（若刚完成安装，重启平板一次后再次运行 CHECK_HWDEC.bat 即可）。' 'Yellow'
    }
    return $allOk
}

function Invoke-Rollback {
    Log '=== 正在回滚 TB710FU 显示/触控/Iris 硬解补丁 ===' 'Yellow'

    $state = $null
    if (Test-Path -LiteralPath $StateFile) {
        try { $state = Get-Content -LiteralPath $StateFile -Raw -Encoding UTF8 | ConvertFrom-Json } catch {}
    }

    # 1. 卸载 QcomIris MFT、设备节点、驱动包与固件
    Log '[1/4] 卸载 QcomIris 驱动、MFT 与 VPU 固件...' 'Cyan'
    if (Test-Path -LiteralPath 'C:\Windows\System32\WinQcomIrisMft.dll') {
        $null = Run-Native 'C:\Windows\System32\regsvr32.exe' @('/u', '/s', 'C:\Windows\System32\WinQcomIrisMft.dll')
    }
    if (Test-Path -LiteralPath 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll') {
        $null = Run-Native 'C:\Windows\SysWOW64\regsvr32.exe' @('/u', '/s', 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll')
    }
    Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
        ($_.HardwareID -contains 'ROOT\QCOMIRIS') -or ($_.FriendlyName -like '*Iris v3*')
    } | ForEach-Object {
        $null = Run-Native 'pnputil.exe' @('/remove-device', $_.InstanceId)
    }
    foreach ($blk in (((Run-Native 'pnputil.exe' @('/enum-drivers')).Out) -split '(?:\r?\n){2,}')) {
        if ($blk -match 'qcomiris\.inf' -and $blk -match '(oem\d+\.inf)') {
            $null = Run-Native 'pnputil.exe' @('/delete-driver', $Matches[1], '/uninstall', '/force')
            Log "  已卸载 $($Matches[1]) (qcomiris.inf)" 'Gray'
        }
    }
    Remove-Item -LiteralPath 'C:\Windows\System32\drivers\tb710iris\vpu33_4v.mbn' -Force -ErrorAction SilentlyContinue

    # 2. 恢复环境变量
    Log '[2/4] 恢复系统环境变量...' 'Cyan'
    $envNames = @('ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE', 'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA', 'ADRENO_D3D11_VIDEO_ZC', 'MOZ_GFX_SPOOF_DRIVER_VERSION')
    foreach ($ev in $envNames) {
        if ($state -and $state.Env -and ($state.Env.PSObject.Properties.Name -contains $ev)) {
            $oldVal = $state.Env.$ev
            [Environment]::SetEnvironmentVariable($ev, $oldVal, 'Machine')
            Log ("  恢复 {0} = {1}" -f $ev, $(if ($null -eq $oldVal) { '(删除)' } else { $oldVal })) 'Gray'
        } else {
            [Environment]::SetEnvironmentVariable($ev, $null, 'Machine')
        }
    }
    [TbGpuIrisNative]::BroadcastEnvironment()

    # 3. 恢复或清理 Firefox AutoConfig
    Log '[3/4] 恢复 Firefox 全局 AutoConfig...' 'Cyan'
    foreach ($fd in (Get-FirefoxInstallDirs)) {
        $ac = Join-Path $fd 'defaults\pref\autoconfig.js'
        $cfg = Join-Path $fd 'firefox.cfg'
        $bakAc  = Join-Path $BackupRoot 'firefox\autoconfig.js'
        $bakCfg = Join-Path $BackupRoot 'firefox\firefox.cfg'
        if (Test-Path -LiteralPath $bakAc) {
            Copy-Item -LiteralPath $bakAc -Destination $ac -Force
        } elseif (Test-Path -LiteralPath $ac) {
            Remove-Item -LiteralPath $ac -Force -ErrorAction SilentlyContinue
        }
        if (Test-Path -LiteralPath $bakCfg) {
            Copy-Item -LiteralPath $bakCfg -Destination $cfg -Force
        } elseif (Test-Path -LiteralPath $cfg) {
            Remove-Item -LiteralPath $cfg -Force -ErrorAction SilentlyContinue
        }
        Log "  已处理 $fd" 'Gray'
    }

    # 4. 若安装前为旧版 Adreno750 / tb710touch，从 DriverStore 移回旧版包
    Log '[4/4] 检查 Adreno750 / tb710touch 驱动包回退...' 'Cyan'
    $enumTxt = (Run-Native 'pnputil.exe' @('/enum-drivers')).Out
    if ($state -and $state.PreAdrenoVer -and ($state.PreAdrenoVer -ne '1.0.14.0')) {
        foreach ($blk in ($enumTxt -split '(?:\r?\n){2,}')) {
            if ($blk -match 'adreno750\.inf' -and $blk -match '1\.0\.14\.0' -and $blk -match '(oem\d+\.inf)') {
                $r = Run-Native 'pnputil.exe' @('/delete-driver', $Matches[1], '/uninstall', '/force')
                Log "  已移除 Adreno750 1.0.14.0 ($($Matches[1]), rc=$($r.Code))" 'Gray'
            }
        }
    } else {
        Log '  [保留] 安装前已是 Adreno750 1.0.14.0 或无旧版记录，跳过移除显卡驱动。' 'DarkYellow'
    }
    if ($state -and $state.PreTouchVer -and ($state.PreTouchVer -ne '1.0.0.3')) {
        foreach ($blk in ($enumTxt -split '(?:\r?\n){2,}')) {
            if ($blk -match 'tb710touch\.inf' -and $blk -match '1\.0\.0\.3' -and $blk -match '(oem\d+\.inf)') {
                $r = Run-Native 'pnputil.exe' @('/delete-driver', $Matches[1], '/uninstall', '/force')
                Log "  已移除 tb710touch 1.0.0.3 ($($Matches[1]), rc=$($r.Code))" 'Gray'
            }
        }
    } else {
        Log '  [保留] 安装前已是 tb710touch 1.0.0.3 或无旧版记录，跳过移除触控驱动。' 'DarkYellow'
    }
    $null = Run-Native 'pnputil.exe' @('/scan-devices')

    Write-Host ''
    Write-Host '回滚已完成！请重启平板一次以恢复原有驱动与环境状态。' -ForegroundColor Green
    if (-not $NoPrompt) {
        $ans = Read-Host '现在立即重启平板吗？输入 Y 回车重启，直接回车稍后手动重启'
        if ($ans -match '^[Yy]') { shutdown /r /t 0 /f }
    }
}

try {
    if ($VerifyOnly) {
        $ok = Invoke-HwDecVerify
        exit $(if ($ok) { 0 } else { 1 })
    }
    if ($Rollback) {
        Invoke-Rollback
        exit 0
    }

    Log '=== TB710FU WoA 显示(Ring0) / 120Hz触控 / Firefox不卡死 / QcomIris全局硬解免重刷补丁 (2026-12-13) ===' 'Cyan'

    # 校验全部打包文件完整性
    $ExpectedHashes = @{
        'drivers\Adreno750\Adreno750.sys'             = 'BC0C703BF7A3C9F30D061286B07B0F7147EFE7317CAFC1CA73AD1A2CCCBD7EC2'
        'drivers\Adreno750\adreno740_d3d11umd.dll'    = 'CAEF4CFE2F33ABE51FC0FB12B18FBDDA90332FC1AA42A790CA7F6D9C0126AC31'
        'drivers\Adreno750\adreno740_d3d11umd_x86.dll'= '7E35134DBE8D523B050CB9D122A501F40A96EB9021103E272DCD0C00E50133BE'
        'drivers\tb710touch\tb710touch.sys'           = 'C3B907D02D2DB52A610EB0D8D1F29FEA929A7F8C31EC0DC315A85672794EDA98'
        'drivers\QcomIris\QcomIris.sys'               = '080AC8D942DEC9C7D08DD69A037E993628797142D401754EBC7ECB00491F6442'
        'drivers\QcomIris\WinQcomIrisMft.dll'         = '651C4B7317C01E6DA9BA1A1A90CDB128F36E7B034794DBF9D0DEAF5A6E7E79D8'
        'drivers\QcomIris\WinQcomIrisMft_x86.dll'     = 'D31E5B8B67D56102E13DF533046C3BF1240D164ED91BE03596BD68A3A5459098'
        'drivers\QcomIris\vpu33_4v.mbn'               = '55A609C982D0C9DA2066AD38E8BF858EA48EE80D3C3F4A63BDB776883F2D9F7F'
    }
    foreach ($rel in $ExpectedHashes.Keys) {
        $full = Join-Path $Src $rel
        if (-not (Test-Path -LiteralPath $full)) {
            throw "缺少补丁文件: $rel（请先完整解压压缩包再运行）"
        }
        $got = (Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash.ToUpper()
        if ($got -ne $ExpectedHashes[$rel]) {
            throw "文件校验失败 $rel : got=$got"
        }
    }

    # 检查当前系统是否已启用测试签名模式（不依赖 bcdedit 语言区域）
    $bootOpts = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control' -Name 'SystemStartOptions' -ErrorAction SilentlyContinue).SystemStartOptions
    if ($bootOpts -and $bootOpts -notmatch 'TESTSIGNING') {
        Log '  [警告] 当前启动参数未检测到 TESTSIGNING，若驱动无法加载请先确认已开启测试签名模式。' 'Yellow'
    }

    # 首次运行时保存回滚快照
    if (-not (Test-Path -LiteralPath $StateFile)) {
        New-Item -ItemType Directory -Force -Path $BackupRoot | Out-Null
        $preAdreno = Get-PnpDriverInfo 'ACPI\QCOM0750*'
        $preTouch  = Get-PnpDriverInfo 'ACPI\NVT36532*'
        $envSnap = [ordered]@{}
        foreach ($ev in @('ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE', 'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA', 'ADRENO_D3D11_VIDEO_ZC', 'MOZ_GFX_SPOOF_DRIVER_VERSION')) {
            $envSnap[$ev] = [Environment]::GetEnvironmentVariable($ev, 'Machine')
        }
        $stateObj = [ordered]@{
            CreatedAt    = (Get-Date -Format 'o')
            PreAdrenoVer = if ($preAdreno) { $preAdreno.Version } else { $null }
            PreAdrenoInf = if ($preAdreno) { $preAdreno.Inf } else { $null }
            PreTouchVer  = if ($preTouch)  { $preTouch.Version } else { $null }
            PreTouchInf  = if ($preTouch)  { $preTouch.Inf } else { $null }
            Env          = $envSnap
        }
        $ffBakDir = Join-Path $BackupRoot 'firefox'
        New-Item -ItemType Directory -Force -Path $ffBakDir | Out-Null
        foreach ($fd in (Get-FirefoxInstallDirs)) {
            $origAc  = Join-Path $fd 'defaults\pref\autoconfig.js'
            $origCfg = Join-Path $fd 'firefox.cfg'
            if (Test-Path -LiteralPath $origAc) { Copy-Item -LiteralPath $origAc -Destination (Join-Path $ffBakDir 'autoconfig.js') -Force }
            if (Test-Path -LiteralPath $origCfg) { Copy-Item -LiteralPath $origCfg -Destination (Join-Path $ffBakDir 'firefox.cfg') -Force }
        }
        [System.IO.File]::WriteAllText($StateFile, ($stateObj | ConvertTo-Json -Depth 4), [System.Text.UTF8Encoding]::new($false))
        Log "  已保存首次安装前状态快照: $StateFile" 'Gray'
    }

    $cert = Ensure-TestSignCert
    Log "  使用测试签名证书: $($cert.Subject) ($($cert.Thumbprint))" 'Gray'
    $needReboot = $false

    # [1/6] 更新 Adreno 750 驱动包 (v1.0.14.0: Ring0 KMD v1.0.12.0 + v1.8.1 D3D11 UMD + ConditionPass depth=6)
    Log '[1/6] 安装 Adreno 750 驱动 (v1.0.14.0: DWM Ring0 / 开机黑屏修复 / v1.8.1 DXVA + Firefox 防卡死)...' 'Cyan'
    $stageGpu = Join-Path $env:TEMP 'tb710_patch_adreno750'
    if (Test-Path -LiteralPath $stageGpu) { Remove-Item -Recurse -Force $stageGpu }
    New-Item -ItemType Directory -Force -Path $stageGpu | Out-Null
    try {
        foreach ($fn in @('Adreno750.inf', 'Adreno750.sys', 'adreno740_d3d11umd.dll', 'adreno740_d3d11umd_x86.dll')) {
            Copy-Item -LiteralPath (Join-Path $Src "drivers\Adreno750\$fn") -Destination (Join-Path $stageGpu $fn) -Force
        }
        $missingUmd = @()
        foreach ($fn in @('adreno740_d3d12umd.dll', 'vulkan_freedreno.dll', 'adreno740_ogl.dll', 'freedreno_icd.aarch64.json')) {
            $p = Find-UnchangedUmd $fn $false
            if ($p) { Copy-Item -LiteralPath $p -Destination (Join-Path $stageGpu $fn) -Force } else { $missingUmd += $fn }
        }
        foreach ($fn in @('adreno740_d3d12umd_x86.dll', 'vulkan_freedreno_x86.dll', 'adreno740_ogl_x86.dll', 'freedreno_icd.x86.json')) {
            $p = Find-UnchangedUmd $fn $true
            if ($p) { Copy-Item -LiteralPath $p -Destination (Join-Path $stageGpu $fn) -Force } else { $missingUmd += $fn }
        }
        if ($missingUmd.Count -gt 0) {
            throw "系统中缺少现有 Adreno 750 其余 UMD 文件，无法组装完整驱动包: $($missingUmd -join ', ')"
        }
        foreach ($bin in (Get-ChildItem -LiteralPath $stageGpu -File | Where-Object { $_.Extension -in '.sys', '.dll' })) {
            $sig = Set-AuthenticodeSignature -FilePath $bin.FullName -Certificate $cert -HashAlgorithm SHA256
            if ($sig.Status -ne 'Valid') { throw "签名失败 $($bin.Name): $($sig.Status)" }
        }
        $gpuCat = Join-Path $stageGpu 'Adreno750.cat'
        New-FileCatalog -Path $stageGpu -CatalogFilePath $gpuCat -CatalogVersion 2 | Out-Null
        $sigCat = Set-AuthenticodeSignature -FilePath $gpuCat -Certificate $cert -HashAlgorithm SHA256
        if ($sigCat.Status -ne 'Valid') { throw "Adreno750.cat 签名失败: $($sigCat.Status)" }

        $pnpGpu = Run-Native 'pnputil.exe' @('/add-driver', (Join-Path $stageGpu 'Adreno750.inf'), '/install')
        Log "  Adreno750 pnputil rc=$($pnpGpu.Code)" 'Gray'
        if ($pnpGpu.Out) { $DiagLines.Add($pnpGpu.Out) }
        if ($pnpGpu.Code -eq 3010) { $needReboot = $true }
        elseif ($pnpGpu.Code -ne 0 -and $pnpGpu.Code -ne 259) {
            throw "Adreno750 安装失败 (rc=$($pnpGpu.Code)):`n$($pnpGpu.Out)"
        }
        $curGpu = Get-PnpDriverInfo 'ACPI\QCOM0750*'
        Log ("  [OK] Adreno 750 当前状态: Ver=$($curGpu.Version) Status=$($curGpu.Status)") 'Green'
    } finally {
        Remove-Item -Recurse -Force $stageGpu -ErrorAction SilentlyContinue
    }

    # [2/6] 更新 Novatek NT36532 触控驱动 (v1.0.0.3: 120Hz 触控拖动同步流畅度修复)
    Log '[2/6] 安装 Novatek NT36532 触控驱动 (v1.0.0.3: 120Hz 触摸跟手与拖动流畅度修复)...' 'Cyan'
    $stageTouch = Join-Path $env:TEMP 'tb710_patch_touch'
    if (Test-Path -LiteralPath $stageTouch) { Remove-Item -Recurse -Force $stageTouch }
    New-Item -ItemType Directory -Force -Path $stageTouch | Out-Null
    try {
        Copy-Item -LiteralPath (Join-Path $Src 'drivers\tb710touch\tb710touch.inf') -Destination (Join-Path $stageTouch 'tb710touch.inf') -Force
        Copy-Item -LiteralPath (Join-Path $Src 'drivers\tb710touch\tb710touch.sys') -Destination (Join-Path $stageTouch 'tb710touch.sys') -Force
        $sigT = Set-AuthenticodeSignature -FilePath (Join-Path $stageTouch 'tb710touch.sys') -Certificate $cert -HashAlgorithm SHA256
        if ($sigT.Status -ne 'Valid') { throw "tb710touch.sys 签名失败: $($sigT.Status)" }
        $touchCat = Join-Path $stageTouch 'tb710touch.cat'
        New-FileCatalog -Path $stageTouch -CatalogFilePath $touchCat -CatalogVersion 2 | Out-Null
        $sigTCat = Set-AuthenticodeSignature -FilePath $touchCat -Certificate $cert -HashAlgorithm SHA256
        if ($sigTCat.Status -ne 'Valid') { throw "tb710touch.cat 签名失败: $($sigTCat.Status)" }

        $touchInf = Join-Path $stageTouch 'tb710touch.inf'
        $pnpT = Run-Native 'pnputil.exe' @('/add-driver', $touchInf, '/install')
        Log "  tb710touch pnputil rc=$($pnpT.Code)" 'Gray'
        if ($pnpT.Out) { $DiagLines.Add($pnpT.Out) }
        if ($pnpT.Code -eq 3010) { $needReboot = $true }

        $curT = Get-PnpDriverInfo 'ACPI\NVT36532*'
        if ($curT -and $curT.Version -ne '1.0.0.3') {
            $rb = $false
            $okUp = [TbGpuIrisNative]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, 'ACPI\NVT36532', $touchInf, 1, [ref]$rb)
            Log "  tb710touch UpdateDriver ok=$okUp reboot=$rb" 'Gray'
            if ($rb) { $needReboot = $true }
            $curT = Get-PnpDriverInfo 'ACPI\NVT36532*'
        }
        if ($curT) {
            Log ("  [OK] tb710touch 当前状态: Ver=$($curT.Version) Status=$($curT.Status)") 'Green'
        } else {
            Log '  [跳过] 未发现 ACPI\NVT36532 触控设备节点。' 'Yellow'
        }
    } finally {
        Remove-Item -Recurse -Force $stageTouch -ErrorAction SilentlyContinue
    }

    # [3/6] 安装 QcomIris SM8650 VPU 3.3 硬件解码驱动、签名固件与 64/32 位 MFT
    Log '[3/6] 安装 QcomIris SM8650 VPU 3.3 硬解驱动 (v2.6.4.0) + 固件 + 64/32位 MFT...' 'Cyan'
    $fwDir = 'C:\Windows\System32\drivers\tb710iris'
    New-Item -ItemType Directory -Force -Path $fwDir | Out-Null
    Copy-Item -LiteralPath (Join-Path $Src 'drivers\QcomIris\vpu33_4v.mbn') -Destination (Join-Path $fwDir 'vpu33_4v.mbn') -Force

    $stageIris = Join-Path $env:TEMP 'tb710_patch_qcomiris'
    if (Test-Path -LiteralPath $stageIris) { Remove-Item -Recurse -Force $stageIris }
    New-Item -ItemType Directory -Force -Path $stageIris | Out-Null
    try {
        foreach ($fn in @('QcomIris.inf', 'QcomIris.sys', 'WinQcomIrisMft.dll', 'WinQcomIrisMft_x86.dll')) {
            Copy-Item -LiteralPath (Join-Path $Src "drivers\QcomIris\$fn") -Destination (Join-Path $stageIris $fn) -Force
        }
        foreach ($bin in @('QcomIris.sys', 'WinQcomIrisMft.dll', 'WinQcomIrisMft_x86.dll')) {
            $sig = Set-AuthenticodeSignature -FilePath (Join-Path $stageIris $bin) -Certificate $cert -HashAlgorithm SHA256
            if ($sig.Status -ne 'Valid') { throw "签名失败 ${bin}: $($sig.Status)" }
        }
        $irisCat = Join-Path $stageIris 'QcomIris.cat'
        New-FileCatalog -Path $stageIris -CatalogFilePath $irisCat -CatalogVersion 2 | Out-Null
        $sigICat = Set-AuthenticodeSignature -FilePath $irisCat -Certificate $cert -HashAlgorithm SHA256
        if ($sigICat.Status -ne 'Valid') { throw "QcomIris.cat 签名失败: $($sigICat.Status)" }

        $hwId = 'ROOT\QCOMIRIS'
        $mediaGuid = [Guid]'4d36e96c-e325-11ce-bfc1-08002be10318'
        $existingIris = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
            ($_.HardwareID -contains $hwId) -or ($_.InstanceId -like 'ACPI\TB710VPU\*')
        } | Select-Object -First 1
        $targetHwId = $hwId
        if ($existingIris -and $existingIris.InstanceId -like 'ACPI\TB710VPU\*') {
            $targetHwId = 'ACPI\TB710VPU'
        } elseif (-not $existingIris) {
            Log "  创建根枚举设备节点 $hwId..." 'Gray'
            $hSet = [TbGpuIrisNative]::SetupDiCreateDeviceInfoList([ref]$mediaGuid, [IntPtr]::Zero)
            if ($hSet -eq [IntPtr](-1)) { throw 'SetupDiCreateDeviceInfoList 失败' }
            try {
                $devData = New-Object TbGpuIrisNative+SP_DEVINFO_DATA
                $devData.cbSize = [uint32][Runtime.InteropServices.Marshal]::SizeOf($devData)
                if (-not [TbGpuIrisNative]::SetupDiCreateDeviceInfoW($hSet, 'MEDIA', [ref]$mediaGuid, 'Qualcomm SM8650 Iris v3.3 Hardware Video Decoder & Encoder', [IntPtr]::Zero, 1, [ref]$devData)) {
                    throw "SetupDiCreateDeviceInfoW 失败: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
                }
                $hwBytes = [Text.Encoding]::Unicode.GetBytes($hwId + "`0`0")
                if (-not [TbGpuIrisNative]::SetupDiSetDeviceRegistryPropertyW($hSet, [ref]$devData, 1, $hwBytes, [uint32]$hwBytes.Length)) {
                    throw "SetupDiSetDeviceRegistryPropertyW 失败: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
                }
                if (-not [TbGpuIrisNative]::SetupDiCallClassInstaller(0x19, $hSet, [ref]$devData)) {
                    throw "SetupDiCallClassInstaller 失败: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())"
                }
            } finally {
                [void][TbGpuIrisNative]::SetupDiDestroyDeviceInfoList($hSet)
            }
        }

        $irisInf = Join-Path $stageIris 'QcomIris.inf'
        $pnpI = Run-Native 'pnputil.exe' @('/add-driver', $irisInf)
        if ($pnpI.Out) { $DiagLines.Add($pnpI.Out) }
        $rbI = $false
        $okI = [TbGpuIrisNative]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $targetHwId, $irisInf, 1, [ref]$rbI)
        Log "  QcomIris UpdateDriver($targetHwId): ok=$okI reboot=$rbI err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())" 'Gray'
        if (-not $okI) { throw "QcomIris 驱动绑定失败 (err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error()))" }
        if ($rbI) { $needReboot = $true }

        if (-not (Test-Path -LiteralPath 'C:\Windows\System32\WinQcomIrisMft.dll')) {
            Copy-Item -LiteralPath (Join-Path $stageIris 'WinQcomIrisMft.dll') -Destination 'C:\Windows\System32\WinQcomIrisMft.dll' -Force
        }
        if (-not (Test-Path -LiteralPath 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll')) {
            Copy-Item -LiteralPath (Join-Path $stageIris 'WinQcomIrisMft_x86.dll') -Destination 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll' -Force
        }
        $r64 = Run-Native 'C:\Windows\System32\regsvr32.exe' @('/s', 'C:\Windows\System32\WinQcomIrisMft.dll')
        $r32 = Run-Native 'C:\Windows\SysWOW64\regsvr32.exe' @('/s', 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll')
        if ($r64.Code -ne 0 -or $r32.Code -ne 0) {
            throw "WinQcomIrisMft 注册失败: 64bit=$($r64.Code), 32bit=$($r32.Code)"
        }
        Log '  [OK] QcomIris v2.6.4.0 与 64/32 位 Media Foundation MFT 已就绪。' 'Green'
    } finally {
        Remove-Item -Recurse -Force $stageIris -ErrorAction SilentlyContinue
    }

    # [4/6] 配置全局环境变量、Edge/Chrome 策略、Vulkan ICD 及 AppContainer 权限
    Log '[4/6] 配置全局硬解环境变量、浏览器策略与 AppContainer 权限...' 'Cyan'
    $machineVars = [ordered]@{
        'ADRENO_D3D11_VIDEO_ENABLE_IRIS_DECODE' = '1'
        'ADRENO_D3D11_VIDEO_ENABLE_AV1_DXVA'    = '1'
        'ADRENO_D3D11_VIDEO_ZC'                 = '0'
        'MOZ_GFX_SPOOF_DRIVER_VERSION'          = '31.0.128.0'
    }
    foreach ($kv in $machineVars.GetEnumerator()) {
        [Environment]::SetEnvironmentVariable($kv.Key, $kv.Value, 'Machine')
        [Environment]::SetEnvironmentVariable($kv.Key, $kv.Value, 'Process')
    }
    [TbGpuIrisNative]::BroadcastEnvironment()

    foreach ($pol in @('HKLM\SOFTWARE\Policies\Microsoft\Edge', 'HKLM\SOFTWARE\Policies\Google\Chrome')) {
        $null = Run-Native 'reg.exe' @('add', $pol, '/v', 'RendererCodeIntegrityEnabled', '/t', 'REG_DWORD', '/d', '0', '/f')
        $null = Run-Native 'reg.exe' @('add', $pol, '/v', 'HardwareAccelerationModeEnabled', '/t', 'REG_DWORD', '/d', '1', '/f')
    }
    $null = Run-Native 'reg.exe' @('add', 'HKLM\SOFTWARE\Khronos\Vulkan\Drivers', '/v', 'C:\Windows\System32\freedreno_icd.aarch64.json', '/t', 'REG_DWORD', '/d', '0', '/f')
    $null = Run-Native 'reg.exe' @('add', 'HKLM\SOFTWARE\WOW6432Node\Khronos\Vulkan\Drivers', '/v', 'C:\Windows\SysWOW64\freedreno_icd.x86.json', '/t', 'REG_DWORD', '/d', '0', '/f')

    foreach ($fn in @('adreno740_d3d11umd.dll', 'adreno740_d3d12umd.dll', 'vulkan_freedreno.dll', 'adreno740_ogl.dll', 'freedreno_icd.aarch64.json', 'WinQcomIrisMft.dll')) {
        Ensure-AppContainerRx (Join-Path 'C:\Windows\System32' $fn)
    }
    foreach ($fn in @('adreno740_d3d11umd_x86.dll', 'adreno740_d3d12umd_x86.dll', 'vulkan_freedreno_x86.dll', 'adreno740_ogl_x86.dll', 'freedreno_icd.x86.json', 'WinQcomIrisMft_x86.dll')) {
        Ensure-AppContainerRx (Join-Path 'C:\Windows\SysWOW64' $fn)
    }
    foreach ($cd in @('C:\ProgramData\Adreno740', 'C:\ProgramData\Adreno740\shader_cache', 'C:\ProgramData\Adreno740\shader_cache\dxvk', 'C:\ProgramData\Adreno740\shader_cache\vulkan', 'C:\ProgramData\Adreno740\shader_cache\opengl', 'C:\ProgramData\Adreno740\vkd3d_cache')) {
        New-Item -ItemType Directory -Force -Path $cd | Out-Null
    }
    $null = Run-Native 'icacls.exe' @('C:\ProgramData\Adreno740', '/grant', '*S-1-15-2-1:(OI)(CI)(M)', '/grant', '*S-1-15-2-2:(OI)(CI)(M)', '/grant', '*S-1-5-11:(OI)(CI)(M)', '/T', '/Q')
    Log '  [OK] 全局环境变量、Edge/Chrome 策略与 UWP/沙箱权限已生效。' 'Green'

    # [5/6] 部署 Firefox 全局 AutoConfig（适用全部现有与新建配置文件）
    Log '[5/6] 配置 Firefox 全局硬件解码与 WebRender (AutoConfig)...' 'Cyan'
    $ffDirs = Get-FirefoxInstallDirs
    if ($ffDirs.Count -eq 0) {
        Log '  [跳过] 未检测到 Firefox 安装目录（如日后安装 Firefox，重新运行本补丁即可自动配置）。' 'DarkYellow'
    } else {
        foreach ($fd in $ffDirs) {
            $prefDir = Join-Path $fd 'defaults\pref'
            New-Item -ItemType Directory -Force -Path $prefDir | Out-Null
            Copy-Item -LiteralPath (Join-Path $Src 'firefox\autoconfig.js') -Destination (Join-Path $prefDir 'autoconfig.js') -Force
            Copy-Item -LiteralPath (Join-Path $Src 'firefox\firefox.cfg')   -Destination (Join-Path $fd 'firefox.cfg') -Force
            Log "  [OK] 已部署 Firefox 全局 AutoConfig: $fd" 'Green'
        }
        # 检查是否有旧版手动 prefs.js 覆盖了硬解开关
        $ffProfRoot = Join-Path $env:APPDATA 'Mozilla\Firefox\Profiles'
        if (Test-Path -LiteralPath $ffProfRoot) {
            Get-ChildItem -LiteralPath $ffProfRoot -Directory -ErrorAction SilentlyContinue | ForEach-Object {
                $pj = Join-Path $_.FullName 'prefs.js'
                if (Test-Path -LiteralPath $pj) {
                    $hit = Select-String -LiteralPath $pj -Pattern 'media\.hardware-video-decoding\.enabled",\s*false|gfx\.webrender\.software",\s*true' -ErrorAction SilentlyContinue
                    if ($hit) {
                        Log "  [提示] 检测到配置文件 $($_.Name) 的 prefs.js 手动禁用了硬解/WebRender，建议在 about:config 中重置对应项。" 'Yellow'
                    }
                }
            }
        }
    }

    # [6/6] 运行硬件解码与驱动自检并导出诊断日志到桌面
    Log '[6/6] 执行安装后自检...' 'Cyan'
    Start-Sleep -Seconds 2
    $null = Invoke-HwDecVerify

    try {
        [System.IO.File]::WriteAllLines($DiagPath, $DiagLines, [System.Text.UTF8Encoding]::new($true))
        Write-Host "诊断报告已保存到桌面: $DiagPath" -ForegroundColor Gray
    } catch {}

    Write-Host ''
    if ($needReboot) {
        Write-Host '全部修复已安装完成！因显卡/触控驱动文件被系统占用，必须【重启平板一次】才能让新驱动与全局硬解完全生效。' -ForegroundColor Green
    } else {
        Write-Host '全部修复已安装完成！建议【重启平板一次】让所有应用与 DWM 完整应用新驱动与环境变量。' -ForegroundColor Green
    }
    if (-not $NoPrompt) {
        $ans = Read-Host '现在立即重启平板吗？输入 Y 回车重启，直接回车稍后手动重启'
        if ($ans -match '^[Yy]') {
            shutdown /r /t 0 /f
        }
    }
} catch {
    Write-Host "`n[错误] $($_.Exception.Message)" -ForegroundColor Red
    try {
        $DiagLines.Add("[ERROR] $($_.Exception.Message)")
        [System.IO.File]::WriteAllLines($DiagPath, $DiagLines, [System.Text.UTF8Encoding]::new($true))
    } catch {}
    if (-not $NoPrompt) { try { Read-Host '按回车键退出' | Out-Null } catch {} }
    exit 1
}
