#Requires -RunAsAdministrator
<#
  install_touch.ps1 — Test-sign & install TB710FU Novatek NT36532 Native HID Touch Driver
  Target device: ACPI\NVT36532 (enumerated by TB710FU Mu-Silicium DSDT)
  Prerequisites: bcdedit testsigning on & nointegritychecks on (already set by FINISH_WIN11.BAT)
#>
param(
    [string]$Src = $PSScriptRoot,
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'
$LogFile = Join-Path $Src 'install_touch.log'
function Log($msg) {
    $line = "$(Get-Date -Format 'HH:mm:ss') $msg"
    Write-Host $line
    Add-Content -Path $LogFile -Value $line -Encoding UTF8
}

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TbDevInstall {
    [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool UpdateDriverForPlugAndPlayDevicesW(
        IntPtr hwndParent,
        string HardwareId,
        string FullInfPath,
        uint InstallFlags,
        out bool bRebootRequired
    );
}
'@

if ($Uninstall) {
    Log "Uninstalling tb710touch..."
    foreach ($blk in ((pnputil /enum-drivers | Out-String) -split "(?:\r?\n){2,}")) {
        if ($blk -match 'tb710touch\.inf' -and $blk -match '(oem\d+\.inf)') {
            Log "Deleting $($Matches[1])"
            pnputil /delete-driver $Matches[1] /uninstall /force | Out-String | ForEach-Object { Log $_.Trim() }
        }
    }
    return
}

$SysPath = Join-Path $Src 'tb710touch.sys'
$InfPath = Join-Path $Src 'tb710touch.inf'
if (-not (Test-Path $SysPath) -or -not (Test-Path $InfPath)) {
    throw "Missing tb710touch.sys or tb710touch.inf in $Src"
}

Log "=== TB710FU Novatek NT36532 Touch Driver Install ==="
Log "Src = $Src"

# 1. Create or reuse a local test code-signing certificate & trust it
$CertName = 'CN=TB710FU-WOA-TestSign'
$cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq $CertName -and $_.HasPrivateKey } | Select-Object -First 1
if (-not $cert) {
    Log "Creating self-signed code-signing certificate ($CertName)..."
    $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $CertName `
        -CertStoreLocation Cert:\LocalMachine\My -KeyUsage DigitalSignature -KeyExportPolicy Exportable `
        -NotAfter (Get-Date).AddYears(10)
}
$cerPath = Join-Path $env:TEMP 'tb710fu_testsign.cer'
Export-Certificate -Cert $cert -FilePath $cerPath -Force | Out-Null
Import-Certificate -FilePath $cerPath -CertStoreLocation Cert:\LocalMachine\Root | Out-Null
try {
    Import-Certificate -FilePath $cerPath -CertStoreLocation Cert:\LocalMachine\TrustedPublisher | Out-Null
    Log "Certificate trusted in Root & TrustedPublisher: Thumbprint=$($cert.Thumbprint)"
} catch {
    Log "Note: TrustedPublisher import skipped (non-fatal on Win11 26300): $($_.Exception.Message)"
    Log "Certificate trusted in Root: Thumbprint=$($cert.Thumbprint)"
}

# 2. Stage clean package dir, Authenticode-sign .sys, generate & sign .cat (required by Win11 26300)
$PkgDir = Join-Path $env:TEMP 'tb710touch_pkg'
if (Test-Path $PkgDir) { Remove-Item -Recurse -Force $PkgDir }
New-Item -ItemType Directory -Force -Path $PkgDir | Out-Null
Copy-Item -LiteralPath $SysPath -Destination (Join-Path $PkgDir 'tb710touch.sys') -Force
Copy-Item -LiteralPath $InfPath -Destination (Join-Path $PkgDir 'tb710touch.inf') -Force
$PkgSys = Join-Path $PkgDir 'tb710touch.sys'
$PkgInf = Join-Path $PkgDir 'tb710touch.inf'
$PkgCat = Join-Path $PkgDir 'tb710touch.cat'

$sig = Set-AuthenticodeSignature -FilePath $PkgSys -Certificate $cert -HashAlgorithm SHA256
Log "Set-AuthenticodeSignature tb710touch.sys: Status=$($sig.Status)"
New-FileCatalog -Path $PkgDir -CatalogFilePath $PkgCat -CatalogVersion 2 | Out-Null
$sigCat = Set-AuthenticodeSignature -FilePath $PkgCat -Certificate $cert -HashAlgorithm SHA256
Log "Set-AuthenticodeSignature tb710touch.cat: Status=$($sigCat.Status)"

# 3. Check ACPI\NVT36532 device presence
$dev = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ACPI\NVT36532*' } | Select-Object -First 1
if ($dev) {
    Log "Found ACPI device: $($dev.InstanceId) Status=$($dev.Status) Problem=$($dev.Problem)"
} else {
    Log "WARNING: ACPI\NVT36532 not found! Make sure you booted UEFI dbg102+ (with TS00 in DSDT)."
}

# 4. Install driver package via pnputil (with UpdateDriverForPlugAndPlayDevicesW fallback)
Log "Installing via pnputil /add-driver $PkgInf /install..."
$out = (& pnputil /add-driver $PkgInf /install 2>&1) | Out-String
Log $out.Trim()

if ($LASTEXITCODE -ne 0) {
    Log "Fallback: UpdateDriverForPlugAndPlayDevicesW for ACPI\NVT36532..."
    $reboot = $false
    $ok = [TbDevInstall]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, 'ACPI\NVT36532', $PkgInf, 1, [ref]$reboot)
    $err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
    Log "UpdateDriverForPlugAndPlayDevicesW ok=$ok err=$err reboot=$reboot"
}

Start-Sleep -Seconds 2
Log "Current HID / Touch devices:"
Get-PnpDevice -ErrorAction SilentlyContinue |
    Where-Object { $_.InstanceId -like 'ACPI\NVT36532*' -or $_.InstanceId -like 'HID\*17EF*' -or $_.FriendlyName -like '*NT36532*' -or $_.FriendlyName -like '*touch*' } |
    Format-Table Class, Status, Problem, FriendlyName, InstanceId -AutoSize | Out-String | ForEach-Object { Log $_.Trim() }

if (Test-Path 'C:\Windows\tb710touch.log') {
    Log "=== C:\Windows\tb710touch.log ==="
    Log (Get-Content 'C:\Windows\tb710touch.log' -Raw)
} else {
    Log "Note: C:\Windows\tb710touch.log not created yet (check Device Manager status)."
}
