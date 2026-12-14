#Requires -RunAsAdministrator
param(
    [string]$Src = $PSScriptRoot,
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class TbLidRootDev {
    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVINFO_DATA {
        public uint cbSize;
        public Guid ClassGuid;
        public uint DevInst;
        public IntPtr Reserved;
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
}
'@

$HwId = 'ROOT\TB710LID'
$SysClassGuid = [Guid]'4d36e97d-e325-11ce-bfc1-08002be10318'

if ($Uninstall) {
    Write-Host "Uninstalling tb710lid..."
    Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
        ($_.HardwareID -contains $HwId) -or ($_.FriendlyName -like '*TB710FU Hall Lid*')
    } | ForEach-Object {
        pnputil /remove-device $_.InstanceId | Out-Host
    }
    foreach ($blk in ((pnputil /enum-drivers | Out-String) -split "(?:\r?\n){2,}")) {
        if ($blk -match 'tb710lid\.inf' -and $blk -match '(oem\d+\.inf)') {
            pnputil /delete-driver $Matches[1] /uninstall /force | Out-Host
        }
    }
    return
}

$SysPath = Join-Path $Src 'tb710lid.sys'
$InfPath = Join-Path $Src 'tb710lid.inf'
if (-not (Test-Path $SysPath) -or -not (Test-Path $InfPath)) {
    throw "Missing tb710lid.sys or tb710lid.inf in $Src"
}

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

$PkgDir = Join-Path $env:TEMP 'tb710lid_pkg'
if (Test-Path $PkgDir) { Remove-Item -Recurse -Force $PkgDir }
New-Item -ItemType Directory -Force -Path $PkgDir | Out-Null
Copy-Item -LiteralPath $SysPath -Destination (Join-Path $PkgDir 'tb710lid.sys') -Force
Copy-Item -LiteralPath $InfPath -Destination (Join-Path $PkgDir 'tb710lid.inf') -Force
$PkgSys = Join-Path $PkgDir 'tb710lid.sys'
$PkgInf = Join-Path $PkgDir 'tb710lid.inf'
$PkgCat = Join-Path $PkgDir 'tb710lid.cat'

$sig = Set-AuthenticodeSignature -FilePath $PkgSys -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed tb710lid.sys: $($sig.Status)"
New-FileCatalog -Path $PkgDir -CatalogFilePath $PkgCat -CatalogVersion 2 | Out-Null
$sigCat = Set-AuthenticodeSignature -FilePath $PkgCat -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed tb710lid.cat: $($sigCat.Status)"

$existing = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
    ($_.HardwareID -contains $HwId) -or ($_.FriendlyName -like '*TB710FU Hall Lid*')
} | Select-Object -First 1

if (-not $existing) {
    Write-Host "Creating root-enumerated device node $HwId..."
    $hSet = [TbLidRootDev]::SetupDiCreateDeviceInfoList([ref]$SysClassGuid, [IntPtr]::Zero)
    if ($hSet -eq [IntPtr](-1)) { throw "SetupDiCreateDeviceInfoList failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
    try {
        $devData = New-Object TbLidRootDev+SP_DEVINFO_DATA
        $devData.cbSize = [uint32][Runtime.InteropServices.Marshal]::SizeOf($devData)
        $ok = [TbLidRootDev]::SetupDiCreateDeviceInfoW($hSet, 'System', [ref]$SysClassGuid, 'Lenovo TB710FU Hall Lid Switch', [IntPtr]::Zero, 1, [ref]$devData)
        if (-not $ok) { throw "SetupDiCreateDeviceInfoW failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        $hwBytes = [Text.Encoding]::Unicode.GetBytes($HwId + "`0`0")
        $ok = [TbLidRootDev]::SetupDiSetDeviceRegistryPropertyW($hSet, [ref]$devData, 1, $hwBytes, [uint32]$hwBytes.Length)
        if (-not $ok) { throw "SetupDiSetDeviceRegistryPropertyW failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        $ok = [TbLidRootDev]::SetupDiCallClassInstaller(0x19, $hSet, [ref]$devData)
        if (-not $ok) { throw "SetupDiCallClassInstaller failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        Write-Host "Created ROOT\TB710LID devnode."
    } finally {
        [void][TbLidRootDev]::SetupDiDestroyDeviceInfoList($hSet)
    }
} else {
    Write-Host "Existing device found: $($existing.InstanceId) Status=$($existing.Status)"
}

pnputil /add-driver $PkgInf | Out-Host
$reboot = $false
$ok = [TbLidRootDev]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $HwId, $PkgInf, 1, [ref]$reboot)
Write-Host "UpdateDriverForPlugAndPlayDevicesW: ok=$ok reboot=$reboot err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())"

Start-Sleep -Seconds 3
Write-Host "=== PnP Lid Device ==="
Get-PnpDevice -Class System -ErrorAction SilentlyContinue | Where-Object { $_.FriendlyName -like '*TB710FU*' -or ($_.HardwareID -contains $HwId) } | Format-Table -AutoSize Status,FriendlyName,InstanceId

# The scheme only carries lid values once they have been written; without this the Control
# Panel "choose what closing the lid does" dropdown can stay absent on a fresh install.
# Default = 0 (do nothing): this board's S0ix suspend is not proven under Windows, so the
# user picks sleep/hibernate/shutdown themselves.
$LIDGUID = '5ca83367-6e45-459f-a27b-476b1d01c936'
if (-not ((powercfg /q SCHEME_CURRENT SUB_BUTTONS LIDACTION) -match 'LIDACTION')) {
    powercfg /setacvalueindex SCHEME_CURRENT SUB_BUTTONS $LIDGUID 0
    powercfg /setdcvalueindex SCHEME_CURRENT SUB_BUTTONS $LIDGUID 0
    powercfg /setactive SCHEME_CURRENT
    Write-Host "LIDACTION defaults written (AC/DC = do nothing)."
}
Write-Host "=== LIDACTION ==="
powercfg /q SCHEME_CURRENT SUB_BUTTONS LIDACTION | Out-Host
Write-Host "=== C:\Windows\tb710lid.log ==="
if (Test-Path 'C:\Windows\tb710lid.log') {
    Get-Content 'C:\Windows\tb710lid.log' -Tail 30
} else {
    Write-Host "(log file not created yet)"
}
