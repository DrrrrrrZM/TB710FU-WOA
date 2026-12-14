#Requires -Version 5.1
param(
    [switch]$SkipUefi,
    [switch]$Restore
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
    if ($SkipUefi) { $argList += '-SkipUefi' }
    if ($Restore)  { $argList += '-Restore' }
    $p = Start-Process -FilePath 'powershell.exe' -ArgumentList $argList -Verb RunAs -PassThru -Wait
    exit $p.ExitCode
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

function Find-WoaVolumePath {
    $v = Get-Volume | Where-Object { $_.FileSystemLabel -eq 'WOA' } | Select-Object -First 1
    if ($v -and $v.Path) { return $v.Path }
    return $null
}

$SvcName      = 'tb710cpu'
$DriverDst    = 'C:\Windows\System32\drivers\tb710cpu.sys'
$DriverBak    = 'C:\Windows\System32\drivers\tb710cpu.sys.bak-pre-ddr'
$ExpectedUefi = 'EE45094A56F0857FF04A0508C4442FB0DCAE21D16413558F8A35D1BB671CDA54'

if ($Restore) {
    Write-Host '=== 正在回滚内存速率修复补丁 ===' -ForegroundColor Yellow
    if (Test-Path -LiteralPath $DriverBak) {
        [void](Run-Native 'sc.exe' @('stop', $SvcName))
        Start-Sleep -Milliseconds 500
        Copy-Item -LiteralPath $DriverBak -Destination $DriverDst -Force
        [void](Run-Native 'sc.exe' @('start', $SvcName))
        Write-Host '[OK] 已恢复原 tb710cpu.sys' -ForegroundColor Green
    } else {
        Write-Host '[SKIP] 未找到 tb710cpu.sys 备份' -ForegroundColor DarkYellow
    }
    $woaPath = Find-WoaVolumePath
    if ($woaPath) {
        $uefiDst = Join-Path $woaPath 'EFI\WOA\mu-p1-win11.bin'
        $uefiBak = Join-Path $woaPath 'EFI\WOA\mu-p1-win11.bin.bak-pre-ddr'
        if (Test-Path -LiteralPath $uefiBak) {
            Copy-Item -LiteralPath $uefiBak -Destination $uefiDst -Force
            Write-Host '[OK] 已恢复原 mu-p1-win11.bin（重启生效）' -ForegroundColor Green
        } else {
            Write-Host '[SKIP] 未找到 mu-p1-win11.bin 备份' -ForegroundColor DarkYellow
        }
    }
    exit 0
}

Write-Host '=== TB710FU WoA 内存速率与动态调频修复补丁 ===' -ForegroundColor Cyan

# 1. 安装并启动 tb710cpu.sys v1.2.0（新增 RPMh MC0/SH0 动态内存调频）
$SysSrc = Join-Path $PSScriptRoot 'tb710cpu.sys'
if (-not (Test-Path -LiteralPath $SysSrc)) { throw "缺少文件: $SysSrc" }

Write-Host '[1/2] 更新 tb710cpu.sys v1.2.0（启用 RPMh MC0/SH0 动态 DDR 调频）...' -ForegroundColor Yellow

$CertName = 'CN=TB710FU-WOA-TestSign'
$cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq $CertName -and $_.HasPrivateKey } | Select-Object -First 1
if (-not $cert) {
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $CertName `
        -CertStoreLocation Cert:\LocalMachine\My -KeyUsage DigitalSignature -KeyExportPolicy Exportable `
        -NotAfter (Get-Date).AddYears(10)
}
$cerPath = Join-Path $env:TEMP 'tb710fu_testsign.cer'
Export-Certificate -Cert $cert -FilePath $cerPath -Force | Out-Null
if (-not (Get-ChildItem Cert:\LocalMachine\Root | Where-Object { $_.Thumbprint -eq $cert.Thumbprint })) {
    Import-Certificate -FilePath $cerPath -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
}
if (-not (Get-ChildItem Cert:\LocalMachine\TrustedPublisher | Where-Object { $_.Thumbprint -eq $cert.Thumbprint })) {
    Import-Certificate -FilePath $cerPath -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null
}

[void](Run-Native 'sc.exe' @('stop', $SvcName))
Start-Sleep -Milliseconds 500

if ((Test-Path -LiteralPath $DriverDst) -and (-not (Test-Path -LiteralPath $DriverBak))) {
    Copy-Item -LiteralPath $DriverDst -Destination $DriverBak -Force
}

$WorkSys = Join-Path $env:TEMP 'tb710cpu_ddr_signed.sys'
Copy-Item -LiteralPath $SysSrc -Destination $WorkSys -Force
$sig = Set-AuthenticodeSignature -FilePath $WorkSys -Certificate $cert -HashAlgorithm SHA256
if ($sig.Status -ne 'Valid') { throw "驱动签名失败: $($sig.Status)" }

try {
    Copy-Item -LiteralPath $WorkSys -Destination $DriverDst -Force
} catch {
    Move-Item -LiteralPath $DriverDst -Destination ("$DriverDst.old" + [DateTime]::Now.Ticks) -Force
    Copy-Item -LiteralPath $WorkSys -Destination $DriverDst -Force
}

$svcReg = "HKLM:\SYSTEM\CurrentControlSet\Services\$SvcName"
if (-not (Test-Path $svcReg)) { New-Item -Path $svcReg -Force | Out-Null }
Set-ItemProperty -Path $svcReg -Name 'Type'         -Type DWord        -Value 1
Set-ItemProperty -Path $svcReg -Name 'Start'        -Type DWord        -Value 2
Set-ItemProperty -Path $svcReg -Name 'ErrorControl' -Type DWord        -Value 0
Set-ItemProperty -Path $svcReg -Name 'DisplayName'  -Type String       -Value 'Lenovo TB710FU CPU/L3/DDR Frequency Governor (SM8650)'
Set-ItemProperty -Path $svcReg -Name 'ImagePath'    -Type ExpandString -Value 'system32\drivers\tb710cpu.sys'

$paramReg = "$svcReg\Parameters"
if (-not (Test-Path $paramReg)) { New-Item -Path $paramReg -Force | Out-Null }
Set-ItemProperty -Path $paramReg -Name 'Disable'    -Type DWord -Value 0
Set-ItemProperty -Path $paramReg -Name 'ScaleL3'    -Type DWord -Value 1
Set-ItemProperty -Path $paramReg -Name 'ScaleDdr'   -Type DWord -Value 1
Set-ItemProperty -Path $paramReg -Name 'ThermalCap' -Type DWord -Value 1
Set-ItemProperty -Path $paramReg -Name 'MaxTempC'   -Type DWord -Value 72
Set-ItemProperty -Path $paramReg -Name 'ActiveMs'   -Type DWord -Value 15
Set-ItemProperty -Path $paramReg -Name 'IdleMs'     -Type DWord -Value 30

$st = Run-Native 'sc.exe' @('start', $SvcName)
Start-Sleep -Seconds 2
$q = Run-Native 'sc.exe' @('query', $SvcName)
if ($q.Out -notmatch 'RUNNING') {
    throw "tb710cpu 启动失败:`n$($st.Out)`n$($q.Out)"
}
Write-Host '[OK] tb710cpu v1.2.0 已运行，动态 DDR 调频已即时生效（最高 4224 MHz / 8448 MT/s）' -ForegroundColor Green
if (Test-Path 'C:\Windows\tb710cpu.log') {
    Select-String -Path 'C:\Windows\tb710cpu.log' -Pattern 'RPMh DDR:|STAT #' | Select-Object -Last 3 | ForEach-Object { Write-Host ('  ' + $_.Line) -ForegroundColor Gray }
}

# 2. 更新 WOA 分区 UEFI 固件（修正 SMBIOS Type 17 MT/s 换算与 MaxSpeed）
if (-not $SkipUefi) {
    Write-Host '[2/2] 更新 WOA 分区 UEFI 固件（修正任务管理器内存速率显示）...' -ForegroundColor Yellow
    $UefiSrc = Join-Path $PSScriptRoot 'mu-p1-win11.bin'
    if (-not (Test-Path -LiteralPath $UefiSrc)) { throw "缺少文件: $UefiSrc" }
    $srcHash = (Get-FileHash -LiteralPath $UefiSrc -Algorithm SHA256).Hash.ToUpper()
    if ($srcHash -ne $ExpectedUefi) { throw "mu-p1-win11.bin 校验失败: $srcHash" }

    $woaPath = Find-WoaVolumePath
    if (-not $woaPath) { throw '未找到卷标为 WOA 的分区，无法更新 UEFI 固件。' }
    $uefiDst = Join-Path $woaPath 'EFI\WOA\mu-p1-win11.bin'
    $uefiBak = Join-Path $woaPath 'EFI\WOA\mu-p1-win11.bin.bak-pre-ddr'
    if (-not (Test-Path -LiteralPath $uefiDst)) { throw "未找到现有固件: $uefiDst" }
    if (-not (Test-Path -LiteralPath $uefiBak)) {
        Copy-Item -LiteralPath $uefiDst -Destination $uefiBak -Force
        Write-Host '  已备份原固件至 EFI\WOA\mu-p1-win11.bin.bak-pre-ddr' -ForegroundColor Gray
    }
    Copy-Item -LiteralPath $UefiSrc -Destination $uefiDst -Force
    $dstHash = (Get-FileHash -LiteralPath $uefiDst -Algorithm SHA256).Hash.ToUpper()
    if ($dstHash -ne $ExpectedUefi) { throw "写入后校验失败: $dstHash" }
    Write-Host '[OK] UEFI 固件已更新并通过 SHA256 校验（重启后任务管理器将显示正确 MT/s）' -ForegroundColor Green
} else {
    Write-Host '[2/2] 已按参数跳过 UEFI 固件更新' -ForegroundColor DarkYellow
}

Write-Host ''
Write-Host '全部修复完成！动态内存调频已即时生效，重启一次平板后任务管理器内存速率将同步更新。' -ForegroundColor Cyan
