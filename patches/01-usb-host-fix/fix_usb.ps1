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
    $SysPath = Join-Path $Src 'tb710batt.sys'
    $InfPath = Join-Path $Src 'tb710batt.inf'
    if (-not (Test-Path -LiteralPath $SysPath) -or -not (Test-Path -LiteralPath $InfPath)) {
        throw '缺少 tb710batt.sys 或 tb710batt.inf（请先完整解压压缩包再运行）'
    }

    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TbUsbFixApi {
    [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool UpdateDriverForPlugAndPlayDevicesW(
        IntPtr hwndParent, string HardwareId, string FullInfPath,
        uint InstallFlags, out bool bRebootRequired);
}
'@

    Write-Host '=== TB710FU USB 键鼠免重刷修复工具 (tb710batt v1.0.0.15) ===' -ForegroundColor Cyan

    $CertName = 'CN=TB710FU-WOA-TestSign'
    $cert = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue | Where-Object { $_.Subject -eq $CertName -and $_.HasPrivateKey } | Select-Object -First 1
    if (-not $cert) {
        Write-Host '[1/4] 创建本地测试签名证书...' -ForegroundColor Cyan
        $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $CertName `
            -CertStoreLocation Cert:\LocalMachine\My -KeyUsage DigitalSignature -KeyExportPolicy Exportable `
            -NotAfter (Get-Date).AddYears(10)
    }
    if (-not $env:TEMP -or -not (Test-Path $env:TEMP)) { $env:TEMP = 'C:\Windows\Temp' }
    $cerPath = Join-Path $env:TEMP 'tb710fu_testsign.cer'
    [System.IO.File]::WriteAllBytes($cerPath, $cert.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
    foreach ($storeName in @('Root', 'TrustedPublisher')) {
        $exists = Get-ChildItem "Cert:\LocalMachine\$storeName" -ErrorAction SilentlyContinue | Where-Object { $_.Thumbprint -eq $cert.Thumbprint }
        if (-not $exists) {
            & certutil.exe -addstore -f $storeName $cerPath 2>&1 | Out-Null
            if ($LASTEXITCODE -ne 0) {
                $st = New-Object System.Security.Cryptography.X509Certificates.X509Store($storeName, 'LocalMachine')
                $st.Open([System.Security.Cryptography.X509Certificates.OpenFlags]::ReadWrite)
                $st.Add($cert)
                $st.Close()
            }
        }
    }

    Write-Host '[2/4] 签名并打包 tb710batt v1.0.0.15...' -ForegroundColor Cyan
    $stage = Join-Path $env:TEMP 'tb710batt_usbfix_stage'
    if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    Copy-Item -LiteralPath $SysPath -Destination (Join-Path $stage 'tb710batt.sys') -Force
    Copy-Item -LiteralPath $InfPath -Destination (Join-Path $stage 'tb710batt.inf') -Force
    $stSys = Join-Path $stage 'tb710batt.sys'
    $stInf = Join-Path $stage 'tb710batt.inf'
    $stCat = Join-Path $stage 'tb710batt.cat'

    $s1 = Set-AuthenticodeSignature -FilePath $stSys -Certificate $cert -HashAlgorithm SHA256
    if ($s1.Status -ne 'Valid') { throw "tb710batt.sys 签名失败: $($s1.Status)" }
    New-FileCatalog -Path $stage -CatalogFilePath $stCat -CatalogVersion 2 | Out-Null
    $s2 = Set-AuthenticodeSignature -FilePath $stCat -Certificate $cert -HashAlgorithm SHA256
    if ($s2.Status -ne 'Valid') { throw "tb710batt.cat 签名失败: $($s2.Status)" }

    Write-Host '[3/4] 更新 tb710batt 参数（保留 UEFI USB Host 模式 + 保持音频开启）...' -ForegroundColor Cyan
    $paramKey = 'HKLM:\SYSTEM\CurrentControlSet\Services\tb710batt\Parameters'
    if (-not (Test-Path $paramKey)) { New-Item -Path $paramKey -Force | Out-Null }
    Set-ItemProperty -Path $paramKey -Name 'ManageUsbRptr'  -Type DWord -Value 0
    Set-ItemProperty -Path $paramKey -Name 'EnableAdspApps' -Type DWord -Value 1

    Write-Host '[4/4] 安装驱动更新...' -ForegroundColor Cyan
    & pnputil /add-driver $stInf /install 2>&1 | Out-Host
    $reboot = $false
    $ok = [TbUsbFixApi]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, 'ROOT\TB710BATT', $stInf, 1, [ref]$reboot)
    Write-Host "UpdateDriver(ROOT\TB710BATT): ok=$ok rebootRequired=$reboot" -ForegroundColor Gray

    Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
    Write-Host ''
    Write-Host '修复已完成！必须【重启平板】一次，让 UEFI 重新初始化 USB Host 模式并加载新版驱动。' -ForegroundColor Green
    $ans = Read-Host '现在立即重启平板吗？输入 Y 回车重启，直接回车稍后手动重启'
    if ($ans -match '^[Yy]') {
        shutdown /r /t 0 /f
    }
} catch {
    Write-Host "`n[错误] $($_.Exception.Message)" -ForegroundColor Red
    try { Read-Host '按回车键退出' | Out-Null } catch {}
    exit 1
}
