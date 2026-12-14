#Requires -Version 5.1
$ErrorActionPreference = 'Stop'

try { & "$env:SystemRoot\System32\chcp.com" 65001 | Out-Null } catch {}
[Console]::InputEncoding  = [System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding           = [System.Text.UTF8Encoding]::new($false)

$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
if (-not $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Host '需要管理员权限，正在请求 UAC 提权...' -ForegroundColor Yellow
    $p = Start-Process -FilePath 'powershell.exe' -ArgumentList @('-NoProfile','-ExecutionPolicy','Bypass','-File',"`"$PSCommandPath`"") -Verb RunAs -PassThru -Wait
    exit $p.ExitCode
}

try {
    $Src = $PSScriptRoot
    $SysPath = Join-Path $Src 'tb710keys.sys'
    $InfPath = Join-Path $Src 'tb710keys.inf'
    if (-not (Test-Path -LiteralPath $SysPath) -or -not (Test-Path -LiteralPath $InfPath)) {
        throw '缺少 tb710keys.sys 或 tb710keys.inf（请先完整解压压缩包再运行）'
    }

    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TbKeysFixApi {
    [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool UpdateDriverForPlugAndPlayDevicesW(
        IntPtr hwndParent, string HardwareId, string FullInfPath,
        uint InstallFlags, out bool bRebootRequired);
}
'@

    Write-Host '=== TB710FU 幽灵音量条免重刷修复工具 (tb710keys v1.0.0.7) ===' -ForegroundColor Cyan

    $CertName = 'CN=TB710FU-WOA-TestSign'
    $cert = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue | Where-Object { $_.Subject -eq $CertName -and $_.HasPrivateKey } | Select-Object -First 1
    if (-not $cert) {
        Write-Host '[1/4] 创建本地测试签名证书...' -ForegroundColor Cyan
        $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $CertName `
            -CertStoreLocation Cert:\LocalMachine\My -KeyUsage DigitalSignature -KeyExportPolicy Exportable `
            -NotAfter (Get-Date).AddYears(10)
    } else {
        Write-Host '[1/4] 复用已有本地测试签名证书...' -ForegroundColor Cyan
    }
    if (-not $env:TEMP -or -not (Test-Path $env:TEMP)) { $env:TEMP = 'C:\Windows\Temp' }
    $cerPath = Join-Path $env:TEMP 'tb710fu_testsign.cer'
    [System.IO.File]::WriteAllBytes($cerPath, $cert.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
    foreach ($storeName in @('Root', 'TrustedPublisher')) {
        $exists = Get-ChildItem "Cert:\LocalMachine\$storeName" -ErrorAction SilentlyContinue | Where-Object { $_.Thumbprint -eq $cert.Thumbprint }
        if (-not $exists) {
            $prevPref = $ErrorActionPreference
            $ErrorActionPreference = 'Continue'
            & certutil.exe -addstore -f $storeName $cerPath | Out-Null
            $rc = $LASTEXITCODE
            $ErrorActionPreference = $prevPref
            if ($rc -ne 0) {
                $st = New-Object System.Security.Cryptography.X509Certificates.X509Store($storeName, 'LocalMachine')
                $st.Open([System.Security.Cryptography.X509Certificates.OpenFlags]::ReadWrite)
                $st.Add($cert)
                $st.Close()
            }
        }
    }

    Write-Host '[2/4] 签名并打包 tb710keys v1.0.0.7...' -ForegroundColor Cyan
    $stage = Join-Path $env:TEMP 'tb710keys_fix_stage'
    if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    Copy-Item -LiteralPath $SysPath -Destination (Join-Path $stage 'tb710keys.sys') -Force
    Copy-Item -LiteralPath $InfPath -Destination (Join-Path $stage 'tb710keys.inf') -Force
    $stSys = Join-Path $stage 'tb710keys.sys'
    $stInf = Join-Path $stage 'tb710keys.inf'
    $stCat = Join-Path $stage 'tb710keys.cat'

    $s1 = Set-AuthenticodeSignature -FilePath $stSys -Certificate $cert -HashAlgorithm SHA256
    if ($s1.Status -ne 'Valid') { throw "tb710keys.sys 签名失败: $($s1.Status)" }
    New-FileCatalog -Path $stage -CatalogFilePath $stCat -CatalogVersion 2 | Out-Null
    $s2 = Set-AuthenticodeSignature -FilePath $stCat -Certificate $cert -HashAlgorithm SHA256
    if ($s2.Status -ne 'Valid') { throw "tb710keys.cat 签名失败: $($s2.Status)" }

    Write-Host '[3/4] 安装并热更新按键驱动...' -ForegroundColor Cyan
    $prevPref = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    & pnputil /add-driver $stInf /install | Out-Host
    $ErrorActionPreference = $prevPref

    $needReboot = $false
    foreach ($hwId in @('ACPI\TB710001', 'ROOT\TB710KEYS')) {
        $reboot = $false
        $ok = [TbKeysFixApi]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $hwId, $stInf, 1, [ref]$reboot)
        Write-Host "UpdateDriver($hwId): ok=$ok rebootRequired=$reboot" -ForegroundColor Gray
        if ($reboot) { $needReboot = $true }
    }

    Start-Sleep -Seconds 2
    Write-Host '[4/4] 校验驱动状态与版本...' -ForegroundColor Cyan
    Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { ($_.InstanceId -like 'ACPI\TB710001\*') -or ($_.InstanceId -like 'ROOT\TB710KEYS\*') } | ForEach-Object {
        $ver = (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName 'DEVPKEY_Device_DriverVersion' -ErrorAction SilentlyContinue).Data
        Write-Host ("  {0}  Status={1}  Version={2}" -f $_.InstanceId, $_.Status, $ver) -ForegroundColor Green
    }

    Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
    Write-Host ''
    if ($needReboot) {
        Write-Host '修复已安装，系统提示需要重启一次以完成生效。' -ForegroundColor Yellow
        $ans = Read-Host '现在立即重启平板吗？输入 Y 回车重启，直接回车稍后手动重启'
        if ($ans -match '^[Yy]') { shutdown /r /t 0 /f }
    } else {
        Write-Host '修复已完成并立即生效，无需重启！' -ForegroundColor Green
    }
} catch {
    Write-Host "`n[错误] $($_.Exception.Message)" -ForegroundColor Red
    try { Read-Host '按回车键退出' | Out-Null } catch {}
    exit 1
}
