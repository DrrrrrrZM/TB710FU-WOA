#Requires -Version 5.1
param(
    [switch]$NoPrompt,
    [switch]$Rollback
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
    if ($NoPrompt) { $argList += '-NoPrompt' }
    if ($Rollback) { $argList += '-Rollback' }
    $p = Start-Process -FilePath 'powershell.exe' -ArgumentList $argList -Verb RunAs -PassThru -Wait
    exit $p.ExitCode
}

$Src        = $PSScriptRoot
$TargetVer  = '1.0.0.4'
$BackupRoot = 'C:\ProgramData\TB710FU_Patches\touch_chg_20261213\backup'
$StateFile  = Join-Path $BackupRoot 'state_backup.json'

function Log([string]$Msg, [string]$Color = 'White') {
    Write-Host ("[{0}] {1}" -f (Get-Date -Format 'HH:mm:ss'), $Msg) -ForegroundColor $Color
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

function Get-TouchPnpInfo {
    $dev = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ACPI\NVT36532*' } | Select-Object -First 1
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
    $cert = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue |
        Where-Object { $_.Subject -eq $certName -and $_.HasPrivateKey } | Select-Object -First 1
    if (-not $cert) {
        $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $certName `
            -CertStoreLocation Cert:\LocalMachine\My -KeyUsage DigitalSignature -KeyExportPolicy Exportable `
            -NotAfter (Get-Date).AddYears(10)
    }
    if (-not $env:TEMP -or -not (Test-Path $env:TEMP)) { $env:TEMP = 'C:\Windows\Temp' }
    $cerPath = Join-Path $env:TEMP 'tb710fu_testsign.cer'
    [System.IO.File]::WriteAllBytes($cerPath, $cert.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
    foreach ($storeName in @('Root', 'TrustedPublisher')) {
        $exists = Get-ChildItem "Cert:\LocalMachine\$storeName" -ErrorAction SilentlyContinue |
            Where-Object { $_.Thumbprint -eq $cert.Thumbprint }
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

function Invoke-Rollback {
    Log '=== TB710FU 充电触控断触修复回滚 ===' 'Cyan'
    $enumTxt = (Run-Native 'pnputil.exe' @('/enum-drivers')).Out
    $removed = 0
    foreach ($blk in ($enumTxt -split '(?:\r?\n){2,}')) {
        if ($blk -match 'tb710touch\.inf' -and $blk -match [regex]::Escape($TargetVer) -and $blk -match '(oem\d+\.inf)') {
            $oem = $Matches[1]
            $r = Run-Native 'pnputil.exe' @('/delete-driver', $oem, '/uninstall', '/force')
            Log "  已卸载并移除 tb710touch $TargetVer ($oem, rc=$($r.Code))" 'Yellow'
            $removed++
        }
    }
    if ($removed -eq 0) {
        Log "  未在 DriverStore 中找到 tb710touch $TargetVer 驱动包。" 'Gray'
    } else {
        $null = Run-Native 'pnputil.exe' @('/scan-devices')
        Start-Sleep -Seconds 2
        $cur = Get-TouchPnpInfo
        if ($cur) {
            Log "  回滚后当前驱动: Ver=$($cur.Version) Inf=$($cur.Inf) Status=$($cur.Status)" 'Green'
        }
        Log '  回滚完成。' 'Green'
    }
}

try {
    if ($Rollback) {
        Invoke-Rollback
        exit 0
    }

    Log "=== TB710FU WoA 充电触控断触修复补丁 (tb710touch v$TargetVer) ===" 'Cyan'

    $ExpectedHashes = @{
        'tb710touch.sys' = '73609967909DBF366452084CE3F9C04C8884D15D24F58F9687B90511C780DA85'
        'tb710touch.inf' = '84AE13683BA8D04A1AEDB1E85CDFBE205E500E47866AE8F75701A520771074E6'
    }
    foreach ($rel in $ExpectedHashes.Keys) {
        $full = Join-Path $Src $rel
        if (-not (Test-Path -LiteralPath $full)) {
            throw "缺少补丁文件: $rel（请先完整解压压缩包再运行）"
        }
        $got = (Get-FileHash -LiteralPath $full -Algorithm SHA256).Hash.ToUpper()
        if ($got -ne $ExpectedHashes[$rel]) {
            throw "文件完整性校验失败 $rel : got=$got"
        }
    }
    Log '[1/4] 补丁文件 SHA-256 校验通过。' 'Green'

    $bootOpts = (Get-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control' -Name 'SystemStartOptions' -ErrorAction SilentlyContinue).SystemStartOptions
    if ($bootOpts -and $bootOpts -notmatch 'TESTSIGNING') {
        Log '  [警告] 未检测到 TESTSIGNING 启动参数，若驱动加载失败请先开启测试签名模式。' 'Yellow'
    }

    $preTouch = Get-TouchPnpInfo
    if (-not $preTouch) {
        throw '未检测到 ACPI\NVT36532 触控设备节点，请确认本机为 TB710FU WoA 系统。'
    }
    if (-not (Test-Path -LiteralPath $StateFile)) {
        New-Item -ItemType Directory -Force -Path $BackupRoot | Out-Null
        $state = [ordered]@{
            CreatedAt   = (Get-Date -Format 'o')
            PreTouchVer = $preTouch.Version
            PreTouchInf = $preTouch.Inf
        }
        [System.IO.File]::WriteAllText($StateFile, ($state | ConvertTo-Json -Depth 3), [System.Text.UTF8Encoding]::new($false))
        if (Test-Path -LiteralPath 'C:\Windows\System32\drivers\tb710touch.sys') {
            Copy-Item -LiteralPath 'C:\Windows\System32\drivers\tb710touch.sys' -Destination (Join-Path $BackupRoot 'tb710touch.sys.bak') -Force
        }
        Log "  已备份当前触控驱动信息至 $BackupRoot (原版本: $($state.PreTouchVer))" 'Gray'
    }

    $cert = Ensure-TestSignCert
    Log "[2/4] 使用测试签名证书: $($cert.Subject)" 'Gray'

    $stage = Join-Path $env:TEMP 'tb710_touch_chg_stage'
    if (Test-Path -LiteralPath $stage) { Remove-Item -Recurse -Force $stage }
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    $needReboot = $false

    try {
        Copy-Item -LiteralPath (Join-Path $Src 'tb710touch.inf') -Destination (Join-Path $stage 'tb710touch.inf') -Force
        Copy-Item -LiteralPath (Join-Path $Src 'tb710touch.sys') -Destination (Join-Path $stage 'tb710touch.sys') -Force

        Log '[3/4] 正在测试签名并生成目录文件...' 'Cyan'
        $sigSys = Set-AuthenticodeSignature -FilePath (Join-Path $stage 'tb710touch.sys') -Certificate $cert -HashAlgorithm SHA256
        if ($sigSys.Status -ne 'Valid') { throw "tb710touch.sys 签名失败: $($sigSys.Status)" }

        $cat = Join-Path $stage 'tb710touch.cat'
        New-FileCatalog -Path $stage -CatalogFilePath $cat -CatalogVersion 2 | Out-Null
        $sigCat = Set-AuthenticodeSignature -FilePath $cat -Certificate $cert -HashAlgorithm SHA256
        if ($sigCat.Status -ne 'Valid') { throw "tb710touch.cat 签名失败: $($sigCat.Status)" }

        Log "[4/4] 正在通过 pnputil 安装 tb710touch v$TargetVer..." 'Cyan'
        $infStage = Join-Path $stage 'tb710touch.inf'
        $pnp = Run-Native 'pnputil.exe' @('/add-driver', $infStage, '/install')
        if ($pnp.Out) { Write-Host $pnp.Out -ForegroundColor DarkGray }
        if ($pnp.Code -eq 3010) { $needReboot = $true }
        elseif ($pnp.Code -ne 0 -and $pnp.Code -ne 259) {
            throw "pnputil 安装失败 (rc=$($pnp.Code))"
        }

        Start-Sleep -Seconds 2
        $postTouch = Get-TouchPnpInfo
        if (-not $postTouch -or $postTouch.Version -ne $TargetVer) {
            Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TbTouchNative {
    [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    public static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr hwndParent, string HardwareId, string FullInfPath, uint InstallFlags, out bool bRebootRequired);
}
'@ -ErrorAction SilentlyContinue
            $rb = $false
            $okUp = [TbTouchNative]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, 'ACPI\NVT36532', $infStage, 1, [ref]$rb)
            Log "  UpdateDriverForPlugAndPlayDevicesW ok=$okUp reboot=$rb" 'Gray'
            if ($rb) { $needReboot = $true }
            Start-Sleep -Seconds 2
            $postTouch = Get-TouchPnpInfo
        }

        Log ("安装完成！当前触控驱动: Ver={0} Inf={1} Status={2}" -f $postTouch.Version, $postTouch.Inf, $postTouch.Status) 'Green'
        if (Test-Path -LiteralPath 'C:\Windows\tb710touch.log') {
            Log '驱动启动日志 (C:\Windows\tb710touch.log):' 'Cyan'
            Get-Content -LiteralPath 'C:\Windows\tb710touch.log' -TotalCount 8 | ForEach-Object { Write-Host "  $_" -ForegroundColor Gray }
        }
        if ($needReboot) {
            Log '系统提示需重启一次平板以完成驱动切换。' 'Yellow'
        } else {
            Log '驱动已热加载生效，无需重启即可使用。' 'Green'
        }
    } finally {
        Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
    }

    if ($needReboot -and -not $NoPrompt) {
        $ans = Read-Host '是否立即重启平板使驱动完全生效？(Y/N)'
        if ($ans -match '^[Yy]') {
            Start-Process 'shutdown.exe' -ArgumentList '/r /t 2 /f'
        }
    }
} catch {
    Log "[ERROR] $($_.Exception.Message)" 'Red'
    exit 1
}
