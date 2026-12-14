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
    $argList = @('-NoProfile','-ExecutionPolicy','Bypass','-File',"`"$PSCommandPath`"")
    if ($Rollback) { $argList += '-Rollback' }
    if ($NoPrompt) { $argList += '-NoPrompt' }
    $p = Start-Process -FilePath 'powershell.exe' -ArgumentList $argList -Verb RunAs -PassThru -Wait
    exit $p.ExitCode
}

function Invoke-Native {
    param([string]$FilePath, [string[]]$Arguments)
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $FilePath @Arguments | Out-Host
        return $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prev
    }
}

function Set-RegDwordSafe {
    param([string]$Path, [string]$Name, [int]$Value)
    if (-not (Test-Path -LiteralPath $Path)) { return $false }
    try {
        Set-ItemProperty -LiteralPath $Path -Name $Name -Value $Value -Type DWord -Force
        return $true
    } catch {
        Write-Host "  [跳过] 无法写入 $Path\$Name : $($_.Exception.Message)" -ForegroundColor Yellow
        return $false
    }
}

try {
    $Src = $PSScriptRoot
    $ClassBase = 'HKLM:\SYSTEM\CurrentControlSet\Control\Class\{4d36e972-e325-11ce-bfc1-08002be10318}'
    $WlanClassKeys = @()
    Get-ChildItem -LiteralPath $ClassBase -ErrorAction SilentlyContinue | ForEach-Object {
        $p = Get-ItemProperty -LiteralPath $_.PSPath -ErrorAction SilentlyContinue
        if ($p -and (($p.MatchingDeviceId -like 'PCI\VEN_17CB&DEV_1107*') -or ($p.DriverDesc -match 'FastConnect.*7800|Qualcomm.*7850'))) {
            $WlanClassKeys += $_.PSPath
        }
    }

    $PciEpKeys = @()
    Get-ChildItem -Path 'HKLM:\SYSTEM\CurrentControlSet\Enum\PCI\VEN_17CB&DEV_1107*' -ErrorAction SilentlyContinue | ForEach-Object {
        Get-ChildItem -LiteralPath $_.PSPath -ErrorAction SilentlyContinue | ForEach-Object {
            $dp = Join-Path $_.PSPath 'Device Parameters'
            if (Test-Path -LiteralPath $dp) { $PciEpKeys += $dp }
        }
    }

    if ($Rollback) {
        Write-Host '=== TB710FU WoA Wi-Fi 策略回滚 ===' -ForegroundColor Cyan
        foreach ($k in $WlanClassKeys) {
            Write-Host "[1/3] 恢复网卡注册表: $k" -ForegroundColor Cyan
            Set-ItemProperty -LiteralPath $k -Name '*IdleRestriction' -Value '0' -Type String -Force
            foreach ($n in @('PCIEPolicy','S0IdleEnable','S0D3ColdEnable','IdlePowerSave','PcieLinkRetry','DisableSocRetention','PnPCapabilities')) {
                Remove-ItemProperty -LiteralPath $k -Name $n -ErrorAction SilentlyContinue
            }
        }
        Write-Host '[2/3] 恢复 PCIe 设备参数...' -ForegroundColor Cyan
        foreach ($dp in $PciEpKeys) {
            $g = Join-Path $dp 'e5b3b5ac-9725-4f78-963f-03dfb1d828c7'
            $w = Join-Path $dp 'WDF'
            Set-RegDwordSafe -Path $g -Name 'ASPMOptIn' -Value 1 | Out-Null
            Set-RegDwordSafe -Path $g -Name 'D3ColdSupported' -Value 1 | Out-Null
            Set-RegDwordSafe -Path $w -Name 'WdfDirectedPowerTransitionEnable' -Value 1 | Out-Null
        }
        Write-Host '[3/3] 恢复电源方案与网卡省电设置...' -ForegroundColor Cyan
        Invoke-Native 'powercfg.exe' @('/setacvalueindex','SCHEME_CURRENT','SUB_PCIEXPRESS','ASPM','2') | Out-Null
        Invoke-Native 'powercfg.exe' @('/setdcvalueindex','SCHEME_CURRENT','SUB_PCIEXPRESS','ASPM','2') | Out-Null
        Invoke-Native 'powercfg.exe' @('/setacvalueindex','SCHEME_CURRENT','19cbb8fa-5279-450e-9fac-8a3d5fedd0c1','12bbebe6-58d6-4636-95bb-3217ef867c1a','0') | Out-Null
        Invoke-Native 'powercfg.exe' @('/setdcvalueindex','SCHEME_CURRENT','19cbb8fa-5279-450e-9fac-8a3d5fedd0c1','12bbebe6-58d6-4636-95bb-3217ef867c1a','2') | Out-Null
        Invoke-Native 'powercfg.exe' @('/setactive','SCHEME_CURRENT') | Out-Null
        Get-NetAdapter -ErrorAction SilentlyContinue | Where-Object { $_.InterfaceDescription -match 'FastConnect|Qualcomm' -and $_.Status -ne 'Not Present' } | ForEach-Object {
            Set-NetAdapterPowerManagement -Name $_.Name -SelectiveSuspend Enabled -ErrorAction SilentlyContinue
        }
        Write-Host ''
        Write-Host '已恢复默认省电策略，请重启平板生效。' -ForegroundColor Green
        exit 0
    }

    $SysPath = Join-Path $Src 'tb710wcn.sys'
    $InfPath = Join-Path $Src 'tb710wcn.inf'
    if (-not (Test-Path -LiteralPath $SysPath) -or -not (Test-Path -LiteralPath $InfPath)) {
        throw '缺少 tb710wcn.sys 或 tb710wcn.inf（请先完整解压压缩包再运行）'
    }

    Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TbWcnFixApi {
    [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool UpdateDriverForPlugAndPlayDevicesW(
        IntPtr hwndParent, string HardwareId, string FullInfPath,
        uint InstallFlags, out bool bRebootRequired);
}
'@

    Write-Host '=== TB710FU WoA Wi-Fi 掉驱动/掉线免重刷修复工具 (v1.0.0.3) ===' -ForegroundColor Cyan

    Write-Host '[1/5] 关闭 WCN7850 激进省电与 D3Cold/ASPM 注册表参数...' -ForegroundColor Cyan
    if ($WlanClassKeys.Count -eq 0) {
        Write-Host '  [警告] 未找到 FastConnect 7800 网卡注册表项' -ForegroundColor Yellow
    }
    foreach ($k in $WlanClassKeys) {
        Write-Host "  配置: $k" -ForegroundColor Gray
        Set-ItemProperty -LiteralPath $k -Name 'PCIEPolicy'          -Value 1   -Type DWord  -Force
        Set-ItemProperty -LiteralPath $k -Name 'S0IdleEnable'        -Value 0   -Type DWord  -Force
        Set-ItemProperty -LiteralPath $k -Name 'S0D3ColdEnable'      -Value 0   -Type DWord  -Force
        Set-ItemProperty -LiteralPath $k -Name 'IdlePowerSave'       -Value 0   -Type DWord  -Force
        Set-ItemProperty -LiteralPath $k -Name 'PcieLinkRetry'       -Value 1   -Type DWord  -Force
        Set-ItemProperty -LiteralPath $k -Name 'DisableSocRetention' -Value 1   -Type DWord  -Force
        Set-ItemProperty -LiteralPath $k -Name 'PnPCapabilities'     -Value 24  -Type DWord  -Force
        Set-ItemProperty -LiteralPath $k -Name '*IdleRestriction'    -Value '1' -Type String -Force
    }
    foreach ($dp in $PciEpKeys) {
        $g = Join-Path $dp 'e5b3b5ac-9725-4f78-963f-03dfb1d828c7'
        $w = Join-Path $dp 'WDF'
        Set-RegDwordSafe -Path $g -Name 'ASPMOptIn' -Value 0 | Out-Null
        Set-RegDwordSafe -Path $g -Name 'D3ColdSupported' -Value 0 | Out-Null
        Set-RegDwordSafe -Path $w -Name 'WdfDirectedPowerTransitionEnable' -Value 0 | Out-Null
    }

    Write-Host '[2/5] 调整电源方案（AC/DC 关闭 PCIe ASPM、无线设为最高性能）...' -ForegroundColor Cyan
    Invoke-Native 'powercfg.exe' @('/setacvalueindex','SCHEME_CURRENT','SUB_PCIEXPRESS','ASPM','0') | Out-Null
    Invoke-Native 'powercfg.exe' @('/setdcvalueindex','SCHEME_CURRENT','SUB_PCIEXPRESS','ASPM','0') | Out-Null
    Invoke-Native 'powercfg.exe' @('/setacvalueindex','SCHEME_CURRENT','19cbb8fa-5279-450e-9fac-8a3d5fedd0c1','12bbebe6-58d6-4636-95bb-3217ef867c1a','0') | Out-Null
    Invoke-Native 'powercfg.exe' @('/setdcvalueindex','SCHEME_CURRENT','19cbb8fa-5279-450e-9fac-8a3d5fedd0c1','12bbebe6-58d6-4636-95bb-3217ef867c1a','0') | Out-Null
    Invoke-Native 'powercfg.exe' @('/setactive','SCHEME_CURRENT') | Out-Null
    Get-NetAdapter -ErrorAction SilentlyContinue | Where-Object { $_.InterfaceDescription -match 'FastConnect|Qualcomm' -and $_.Status -ne 'Not Present' } | ForEach-Object {
        Set-NetAdapterPowerManagement -Name $_.Name -SelectiveSuspend Disabled -ErrorAction SilentlyContinue
    }

    Write-Host '[3/5] 准备本地测试签名证书...' -ForegroundColor Cyan
    $CertName = 'CN=TB710FU-WOA-TestSign'
    $cert = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue | Where-Object { $_.Subject -eq $CertName -and $_.HasPrivateKey } | Select-Object -First 1
    if (-not $cert) {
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
            $rc = Invoke-Native 'certutil.exe' @('-addstore','-f',$storeName,$cerPath)
            if ($rc -ne 0) {
                $st = New-Object System.Security.Cryptography.X509Certificates.X509Store($storeName, 'LocalMachine')
                $st.Open([System.Security.Cryptography.X509Certificates.OpenFlags]::ReadWrite)
                $st.Add($cert)
                $st.Close()
            }
        }
    }

    Write-Host '[4/5] 签名并安装 tb710wcn v1.0.0.3...' -ForegroundColor Cyan
    $stage = Join-Path $env:TEMP 'tb710wcn_fix_stage'
    if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
    New-Item -ItemType Directory -Force -Path $stage | Out-Null
    $stSys = Join-Path $stage 'tb710wcn.sys'
    $stInf = Join-Path $stage 'tb710wcn.inf'
    $stCat = Join-Path $stage 'tb710wcn.cat'
    Copy-Item -LiteralPath $SysPath -Destination $stSys -Force
    Copy-Item -LiteralPath $InfPath -Destination $stInf -Force

    $s1 = Set-AuthenticodeSignature -FilePath $stSys -Certificate $cert -HashAlgorithm SHA256
    if ($s1.Status -ne 'Valid') { throw "tb710wcn.sys 签名失败: $($s1.Status)" }
    New-FileCatalog -Path $stage -CatalogFilePath $stCat -CatalogVersion 2 | Out-Null
    $s2 = Set-AuthenticodeSignature -FilePath $stCat -Certificate $cert -HashAlgorithm SHA256
    if ($s2.Status -ne 'Valid') { throw "tb710wcn.cat 签名失败: $($s2.Status)" }

    Invoke-Native 'pnputil.exe' @('/add-driver', $stInf, '/install') | Out-Null
    $reboot = $false
    $ok = [TbWcnFixApi]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, 'ACPI\TBI0001', $stInf, 1, [ref]$reboot)
    Write-Host "  UpdateDriver(ACPI\TBI0001): ok=$ok rebootRequired=$reboot" -ForegroundColor Gray
    Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue

    Start-Sleep -Seconds 2
    Write-Host '[5/5] 校验状态与版本...' -ForegroundColor Cyan
    Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { ($_.InstanceId -like 'ACPI\TBI0001\*') -or ($_.InstanceId -like 'PCI\VEN_17CB&DEV_1107*') } | ForEach-Object {
        $ver = (Get-PnpDeviceProperty -InstanceId $_.InstanceId -KeyName 'DEVPKEY_Device_DriverVersion' -ErrorAction SilentlyContinue).Data
        Write-Host ("  {0}  Status={1}  Version={2}" -f $_.InstanceId, $_.Status, $ver) -ForegroundColor Green
    }
    foreach ($k in $WlanClassKeys) {
        $p = Get-ItemProperty -LiteralPath $k -ErrorAction SilentlyContinue
        Write-Host ("  Reg: PCIEPolicy={0} S0Idle={1} S0D3Cold={2} IdlePS={3} IdleRestr={4} LinkRetry={5} PnPCaps={6}" -f $p.PCIEPolicy, $p.S0IdleEnable, $p.S0D3ColdEnable, $p.IdlePowerSave, $p.'*IdleRestriction', $p.PcieLinkRetry, $p.PnPCapabilities) -ForegroundColor Green
    }

    Write-Host ''
    Write-Host '修复补丁已安装完成！建议重启平板一次以让所有 PCIe/驱动参数完全生效。' -ForegroundColor Yellow
    if (-not $NoPrompt) {
        $ans = Read-Host '现在立即重启平板吗？输入 Y 回车重启，直接回车稍后手动重启'
        if ($ans -match '^[Yy]') { shutdown /r /t 0 /f }
    }
} catch {
    Write-Host "`n[错误] $($_.Exception.Message)" -ForegroundColor Red
    if (-not $NoPrompt) { try { Read-Host '按回车键退出' | Out-Null } catch {} }
    exit 1
}
