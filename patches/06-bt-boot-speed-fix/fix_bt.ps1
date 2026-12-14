#Requires -Version 5.1
param(
    [switch]$Rollback,
    [switch]$NoPrompt
)
$ErrorActionPreference = 'Stop'

try { & "$env:SystemRoot\System32\chcp.com" 65001 | Out-Null } catch {}
[Console]::InputEncoding  = [System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding           = [System.Text.UTF8Encoding]::new($false)

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host '需要管理员权限，正在请求 UAC 提权...' -ForegroundColor Yellow
    $argList = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"")
    if ($Rollback) { $argList += '-Rollback' }
    if ($NoPrompt) { $argList += '-NoPrompt' }
    $p = Start-Process -FilePath 'powershell.exe' -ArgumentList $argList -Verb RunAs -PassThru -Wait
    exit $p.ExitCode
}

$Src        = $PSScriptRoot
$TargetVer  = '1.0.0.9'
$BackupRoot = 'C:\ProgramData\TB710FU_Patches\bt_boot_20261213\backup'
$MetaFile   = Join-Path $BackupRoot 'backup_meta.json'
$LogPath    = Join-Path $env:SystemRoot 'tb710bt.log'

if (-not ('TbBtFixNative' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class TbBtFixNative {
    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVINFO_DATA {
        public int cbSize;
        public Guid ClassGuid;
        public int DevInst;
        public IntPtr Reserved;
    }

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid g, IntPtr h);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool SetupDiCreateDeviceInfoW(IntPtr set, string name, ref Guid g,
        string desc, IntPtr h, uint flags, ref SP_DEVINFO_DATA d);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr set, ref SP_DEVINFO_DATA d,
        uint prop, byte[] buf, int len);

    [DllImport("setupapi.dll", SetLastError = true)]
    static extern bool SetupDiCallClassInstaller(uint fn, IntPtr set, ref SP_DEVINFO_DATA d);

    [DllImport("setupapi.dll", SetLastError = true)]
    static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);

    [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr hwnd, string hwid,
        string inf, uint flags, out bool reboot);

    const uint DI_DEFAULTINSTALL = 0x00000001;
    const uint DIF_REGISTERDEVICE = 0x00000019;
    const uint SPDRP_HARDWAREID = 0x00000001;

    public static int CreateRootDevice(string devName, string hwid, string description, Guid classGuid) {
        Guid g = classGuid;
        IntPtr set = SetupDiCreateDeviceInfoList(ref g, IntPtr.Zero);
        if (set == IntPtr.Zero) return -1000000 - Marshal.GetLastWin32Error();
        SP_DEVINFO_DATA d = new SP_DEVINFO_DATA();
        d.cbSize = Marshal.SizeOf(typeof(SP_DEVINFO_DATA));
        try {
            if (!SetupDiCreateDeviceInfoW(set, devName, ref g, description, IntPtr.Zero, DI_DEFAULTINSTALL, ref d))
                return -1000001 - Marshal.GetLastWin32Error();
            byte[] hw = Encoding.Unicode.GetBytes(hwid + "\0\0");
            if (!SetupDiSetDeviceRegistryPropertyW(set, ref d, SPDRP_HARDWAREID, hw, hw.Length))
                return -1000002 - Marshal.GetLastWin32Error();
            if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set, ref d))
                return -1000003 - Marshal.GetLastWin32Error();
            return 0;
        } finally {
            SetupDiDestroyDeviceInfoList(set);
        }
    }
}
'@
}

function Invoke-Native {
    param([string]$FilePath, [string[]]$Arguments)
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = (& $FilePath @Arguments 2>&1 | Out-String)
        return [pscustomobject]@{ Code = $LASTEXITCODE; Out = $out.Trim() }
    } finally {
        $ErrorActionPreference = $prev
    }
}

function Get-BtDevInfo {
    $dev = Get-PnpDevice -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -like 'ROOT\TB710BT*' } |
        Select-Object -First 1
    if (-not $dev) { return $null }
    $inf = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName 'DEVPKEY_Device_DriverInfPath' -ErrorAction SilentlyContinue).Data
    $ver = (Get-PnpDeviceProperty -InstanceId $dev.InstanceId -KeyName 'DEVPKEY_Device_DriverVersion' -ErrorAction SilentlyContinue).Data
    return [pscustomobject]@{
        InstanceId = $dev.InstanceId
        Status     = $dev.Status
        Inf        = $inf
        Version    = $ver
    }
}

function Ensure-TestSignCert {
    $certName = 'CN=TB710FU-WOA-TestSign'
    $cert = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue |
        Where-Object { $_.Subject -eq $certName -and $_.HasPrivateKey } |
        Select-Object -First 1
    if (-not $cert) {
        $cert = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue |
            Where-Object { $_.HasPrivateKey -and $_.Subject -match 'TB710' } |
            Select-Object -First 1
    }
    if (-not $cert) {
        $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $certName `
            -CertStoreLocation Cert:\LocalMachine\My -KeyUsage DigitalSignature -KeyExportPolicy Exportable `
            -NotAfter (Get-Date).AddYears(10)
    }
    if (-not $env:TEMP -or -not (Test-Path $env:TEMP)) { $env:TEMP = 'C:\Windows\Temp' }
    $cerPath = Join-Path $env:TEMP 'tb710fu_bt_testsign.cer'
    [System.IO.File]::WriteAllBytes($cerPath, $cert.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
    foreach ($storeName in @('Root', 'TrustedPublisher')) {
        $exists = Get-ChildItem "Cert:\LocalMachine\$storeName" -ErrorAction SilentlyContinue |
            Where-Object { $_.Thumbprint -eq $cert.Thumbprint }
        if (-not $exists) {
            $r = Invoke-Native 'certutil.exe' @('-addstore', '-f', $storeName, $cerPath)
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

function Show-BtStatus {
    $info = Get-BtDevInfo
    if ($info) {
        Write-Host ("  设备: {0}  Status={1}  Version={2}  Inf={3}" -f $info.InstanceId, $info.Status, $info.Version, $info.Inf) -ForegroundColor Green
    } else {
        Write-Host '  [警告] 未检测到 ROOT\TB710BT 设备节点。' -ForegroundColor Yellow
    }
    $svcs = Get-Service BthMini, BthPort, bthserv -ErrorAction SilentlyContinue |
        ForEach-Object { "$($_.Name)=$($_.Status)" }
    if ($svcs) {
        Write-Host ("  服务: " + ($svcs -join ', ')) -ForegroundColor Gray
    }
    if (Test-Path -LiteralPath $LogPath) {
        $hits = Select-String -Path $LogPath -Pattern 'BD_ADDR|bringup ok=|controller READY' -ErrorAction SilentlyContinue |
            Select-Object -Last 4
        foreach ($h in $hits) {
            Write-Host ("  日志: " + $h.Line.Trim()) -ForegroundColor Gray
        }
    }
}

try {
    if ($Rollback) {
        Write-Host '=== TB710FU WoA 蓝牙驱动回滚 ===' -ForegroundColor Cyan
        if (-not (Test-Path -LiteralPath $MetaFile)) {
            throw "未找到备份记录 ($MetaFile)，无法自动回滚。"
        }
        $meta = Get-Content -LiteralPath $MetaFile -Raw -Encoding UTF8 | ConvertFrom-Json
        $bakInf = Get-ChildItem -Path $BackupRoot -Recurse -Filter 'tb710bt.inf' -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if (-not $bakInf) {
            throw "备份目录中未找到 tb710bt.inf ($BackupRoot)。"
        }
        Write-Host "[1/2] 正在还原备份驱动 (原版本 $($meta.OriginalVersion), $($meta.OriginalInf))..." -ForegroundColor Cyan
        $rAdd = Invoke-Native 'pnputil.exe' @('/add-driver', $bakInf.FullName, '/install')
        if ($rAdd.Out) { Write-Host $rAdd.Out -ForegroundColor Gray }
        $reboot = $false
        $ok = [TbBtFixNative]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, 'ROOT\TB710BT', $bakInf.FullName, 5, [ref]$reboot)
        $err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
        Write-Host "  UpdateDriver(ROOT\TB710BT): ok=$ok err=$err reboot=$reboot" -ForegroundColor Gray
        if (-not $ok) { throw "回滚绑定失败 (Win32 err=$err)。" }

        if (Test-Path -LiteralPath 'C:\TB710_DRIVERS\tb710bt') {
            $bakDir = $bakInf.DirectoryName
            foreach ($fn in @('tb710bt.sys', 'tb710bt.inf', 'tb710bt.cat')) {
                $fp = Join-Path $bakDir $fn
                if (Test-Path -LiteralPath $fp) {
                    Copy-Item -LiteralPath $fp -Destination (Join-Path 'C:\TB710_DRIVERS\tb710bt' $fn) -Force
                }
            }
        }
        Start-Sleep -Seconds 3
        Write-Host '[2/2] 回滚结果检查:' -ForegroundColor Cyan
        Show-BtStatus
        Write-Host ''
        Write-Host '回滚完成！建议重启平板一次使蓝牙栈彻底刷新。' -ForegroundColor Yellow
        if (-not $NoPrompt) {
            $ans = Read-Host '现在立即重启平板吗？输入 Y 回车重启，直接回车稍后手动重启'
            if ($ans -match '^[Yy]') { shutdown /r /t 0 /f }
        }
        exit 0
    }

    Write-Host "=== TB710FU WoA 蓝牙开机提速修复补丁 (tb710bt v$TargetVer) ===" -ForegroundColor Cyan

    # 1. 环境与文件检查
    Write-Host '[1/5] 检查环境与补丁文件...' -ForegroundColor Cyan
    $SysSrc = Join-Path $Src 'tb710bt.sys'
    $InfSrc = Join-Path $Src 'tb710bt.inf'
    foreach ($f in @($SysSrc, $InfSrc)) {
        if (-not (Test-Path -LiteralPath $f)) { throw "缺少补丁文件: $f" }
    }
    $startOpts = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control' -Name SystemStartOptions -ErrorAction SilentlyContinue).SystemStartOptions
    if ($startOpts -notmatch 'TESTSIGNING') {
        throw '当前系统未启用测试签名模式 (TESTSIGNING)，无法加载自签名驱动。请先开启 testsigning 并重启后再运行。'
    }
    $fwDir = Join-Path $env:SystemRoot 'System32\drivers'
    foreach ($fw in @('hmtbtfw20.tlv', 'hmtnv20.bin')) {
        if (-not (Test-Path -LiteralPath (Join-Path $fwDir $fw))) {
            Write-Host "  [警告] 未在 $fwDir 找到固件 $fw（若尚未部署基础蓝牙固件包，蓝牙可能无法启动）。" -ForegroundColor Yellow
        }
    }

    # 2. 备份现有驱动（仅首次或当前版本低于目标版本时导出）
    Write-Host '[2/5] 备份当前蓝牙驱动...' -ForegroundColor Cyan
    $cur = Get-BtDevInfo
    if ($cur -and $cur.Inf -and ($cur.Inf -like 'oem*.inf') -and (-not (Test-Path -LiteralPath $MetaFile))) {
        $needBak = $true
        try {
            if ($cur.Version -and ([version]$cur.Version -ge [version]$TargetVer)) { $needBak = $false }
        } catch {}
        if ($needBak) {
            New-Item -ItemType Directory -Force -Path $BackupRoot | Out-Null
            $exp = Invoke-Native 'pnputil.exe' @('/export-driver', $cur.Inf, $BackupRoot)
            if ($exp.Code -eq 0) {
                [pscustomobject]@{
                    Timestamp       = (Get-Date -Format 'o')
                    OriginalInf     = $cur.Inf
                    OriginalVersion = $cur.Version
                } | ConvertTo-Json | Set-Content -LiteralPath $MetaFile -Encoding UTF8
                Write-Host "  已导出原驱动 $($cur.Inf) (v$($cur.Version)) -> $BackupRoot" -ForegroundColor Gray
            } else {
                Write-Host "  [警告] 导出原驱动失败 (rc=$($exp.Code))，继续安装。" -ForegroundColor Yellow
            }
        } else {
            Write-Host "  当前已是 v$($cur.Version)，跳过覆盖旧备份。" -ForegroundColor Gray
        }
    } elseif (Test-Path -LiteralPath $MetaFile) {
        Write-Host "  已存在历史备份 ($BackupRoot)，保留不覆盖。" -ForegroundColor Gray
    } else {
        Write-Host '  未检测到旧版 oem INF，跳过备份。' -ForegroundColor Gray
    }

    # 3. 准备证书并签名 .sys + .cat
    Write-Host '[3/5] 准备本地测试签名证书并生成签名包...' -ForegroundColor Cyan
    $cert = Ensure-TestSignCert
    Write-Host "  证书: $($cert.Subject) [$($cert.Thumbprint)]" -ForegroundColor Gray

    $stage = Join-Path $env:TEMP 'tb710bt_boot_fix_stage'
    if (Test-Path -LiteralPath $stage) { Remove-Item -Recurse -Force -LiteralPath $stage }
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    $stSys = Join-Path $stage 'tb710bt.sys'
    $stInf = Join-Path $stage 'tb710bt.inf'
    $stCat = Join-Path $stage 'tb710bt.cat'
    Copy-Item -LiteralPath $SysSrc -Destination $stSys -Force
    Copy-Item -LiteralPath $InfSrc -Destination $stInf -Force

    $s1 = Set-AuthenticodeSignature -FilePath $stSys -Certificate $cert -HashAlgorithm SHA256
    if ($s1.Status -ne 'Valid') { throw "tb710bt.sys 签名失败: $($s1.Status)" }
    New-FileCatalog -Path $stage -CatalogFilePath $stCat -CatalogVersion 2 | Out-Null
    $s2 = Set-AuthenticodeSignature -FilePath $stCat -Certificate $cert -HashAlgorithm SHA256
    if ($s2.Status -ne 'Valid') { throw "tb710bt.cat 签名失败: $($s2.Status)" }

    # 4. 安装并绑定 ROOT\TB710BT
    Write-Host "[4/5] 安装 tb710bt v$TargetVer 并绑定设备..." -ForegroundColor Cyan
    if (-not $cur) {
        $btClassGuid = [Guid]'e0cbf06c-cd8b-4647-bb8a-263b43f0f974'
        $rc = [TbBtFixNative]::CreateRootDevice('TB710BT', 'ROOT\TB710BT',
            'TB710FU WCN7850 Bluetooth (GENI UART)', $btClassGuid)
        if ($rc -ne 0) { throw "创建 ROOT\TB710BT 设备节点失败 (rc=$rc)。" }
        Write-Host '  已创建 ROOT\TB710BT 设备节点。' -ForegroundColor Gray
    }

    $rAdd = Invoke-Native 'pnputil.exe' @('/add-driver', $stInf, '/install')
    if ($rAdd.Out) { Write-Host $rAdd.Out -ForegroundColor Gray }
    if ($rAdd.Code -ne 0 -and $rAdd.Code -ne 3010 -and $rAdd.Code -ne 259) {
        throw "pnputil /add-driver 失败 (rc=$($rAdd.Code))。"
    }

    $reboot = $false
    $ok = [TbBtFixNative]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, 'ROOT\TB710BT', $stInf, 5, [ref]$reboot)
    $err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
    Write-Host "  UpdateDriver(ROOT\TB710BT): ok=$ok err=$err reboot=$reboot" -ForegroundColor Gray
    if (-not $ok) { throw "绑定 tb710bt 驱动失败 (Win32 err=$err)。" }

    if (Test-Path -LiteralPath 'C:\TB710_DRIVERS\tb710bt') {
        Copy-Item -LiteralPath $stSys, $stInf, $stCat -Destination 'C:\TB710_DRIVERS\tb710bt\' -Force
        Write-Host '  已同步更新 C:\TB710_DRIVERS\tb710bt\' -ForegroundColor Gray
    }
    Remove-Item -Recurse -Force -LiteralPath $stage -ErrorAction SilentlyContinue

    # 5. 验证驱动版本与初始化日志
    Write-Host '[5/5] 校验驱动版本与蓝牙状态...' -ForegroundColor Cyan
    Start-Sleep -Seconds 3
    Show-BtStatus

    $after = Get-BtDevInfo
    if (-not $after -or $after.Status -ne 'OK' -or ($after.Version -ne $TargetVer)) {
        throw "安装后校验未达到预期 (Status=$($after.Status), Version=$($after.Version), 预期 OK / $TargetVer)。"
    }

    Write-Host ''
    Write-Host "蓝牙开机提速修复补丁 (v$TargetVer) 已安装完成！请重启平板一次体验开机提速效果。" -ForegroundColor Green
    if (-not $NoPrompt) {
        $ans = Read-Host '现在立即重启平板吗？输入 Y 回车重启，直接回车稍后手动重启'
        if ($ans -match '^[Yy]') { shutdown /r /t 0 /f }
    }
} catch {
    Write-Host "`n[错误] $($_.Exception.Message)" -ForegroundColor Red
    if (-not $NoPrompt) { try { Read-Host '按回车键退出' | Out-Null } catch {} }
    exit 1
}
