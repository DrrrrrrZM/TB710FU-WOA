#Requires -RunAsAdministrator
param(
    [string]$Src = $PSScriptRoot,
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class TbSnsRootDev {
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

$HwId = 'ROOT\TB710SENSORS'
$HidClassGuid = [Guid]'745a17a0-74d3-11d0-b6fe-00a0c90f57da'

if ($Uninstall) {
    Write-Host "Uninstalling tb710sensors..."
    Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
        ($_.HardwareID -contains $HwId) -or ($_.FriendlyName -like '*TB710FU Sensors*')
    } | ForEach-Object {
        pnputil /remove-device $_.InstanceId | Out-Host
    }
    foreach ($blk in ((pnputil /enum-drivers | Out-String) -split "(?:\r?\n){2,}")) {
        if ($blk -match 'tb710sensors\.inf' -and $blk -match '(oem\d+\.inf)') {
            pnputil /delete-driver $Matches[1] /uninstall /force | Out-Host
        }
    }
    return
}

$SysPath = Join-Path $Src 'tb710sensors.sys'
$InfPath = Join-Path $Src 'tb710sensors.inf'
if (-not (Test-Path $SysPath) -or -not (Test-Path $InfPath)) {
    throw "Missing tb710sensors.sys or tb710sensors.inf in $Src"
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

$PkgDir = Join-Path $env:TEMP 'tb710sensors_pkg'
if (Test-Path $PkgDir) { Remove-Item -Recurse -Force $PkgDir }
New-Item -ItemType Directory -Force -Path $PkgDir | Out-Null
Copy-Item -LiteralPath $SysPath -Destination (Join-Path $PkgDir 'tb710sensors.sys') -Force
Copy-Item -LiteralPath $InfPath -Destination (Join-Path $PkgDir 'tb710sensors.inf') -Force
$PkgSys = Join-Path $PkgDir 'tb710sensors.sys'
$PkgInf = Join-Path $PkgDir 'tb710sensors.inf'
$PkgCat = Join-Path $PkgDir 'tb710sensors.cat'

$sig = Set-AuthenticodeSignature -FilePath $PkgSys -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed tb710sensors.sys: $($sig.Status)"
New-FileCatalog -Path $PkgDir -CatalogFilePath $PkgCat -CatalogVersion 2 | Out-Null
$sigCat = Set-AuthenticodeSignature -FilePath $PkgCat -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed tb710sensors.cat: $($sigCat.Status)"

$existing = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
    ($_.HardwareID -contains $HwId) -or ($_.FriendlyName -like '*TB710FU Sensors*')
} | Select-Object -First 1

if (-not $existing) {
    Write-Host "Creating root-enumerated device node $HwId..."
    $hSet = [TbSnsRootDev]::SetupDiCreateDeviceInfoList([ref]$HidClassGuid, [IntPtr]::Zero)
    if ($hSet -eq [IntPtr](-1)) { throw "SetupDiCreateDeviceInfoList failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
    try {
        $devData = New-Object TbSnsRootDev+SP_DEVINFO_DATA
        $devData.cbSize = [uint32][Runtime.InteropServices.Marshal]::SizeOf($devData)
        $ok = [TbSnsRootDev]::SetupDiCreateDeviceInfoW($hSet, 'HIDClass', [ref]$HidClassGuid, 'Lenovo TB710FU Sensors', [IntPtr]::Zero, 1, [ref]$devData)
        if (-not $ok) { throw "SetupDiCreateDeviceInfoW failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        $hwBytes = [Text.Encoding]::Unicode.GetBytes($HwId + "`0`0")
        $ok = [TbSnsRootDev]::SetupDiSetDeviceRegistryPropertyW($hSet, [ref]$devData, 1, $hwBytes, [uint32]$hwBytes.Length)
        if (-not $ok) { throw "SetupDiSetDeviceRegistryPropertyW failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        $ok = [TbSnsRootDev]::SetupDiCallClassInstaller(0x19, $hSet, [ref]$devData)
        if (-not $ok) { throw "SetupDiCallClassInstaller failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        Write-Host "Created ROOT\TB710SENSORS devnode."
    } finally {
        [void][TbSnsRootDev]::SetupDiDestroyDeviceInfoList($hSet)
    }
} else {
    Write-Host "Existing device found: $($existing.InstanceId) Status=$($existing.Status)"
}

pnputil /add-driver $PkgInf | Out-Host
$reboot = $false
$ok = [TbSnsRootDev]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $HwId, $PkgInf, 1, [ref]$reboot)
Write-Host "UpdateDriverForPlugAndPlayDevicesW: ok=$ok reboot=$reboot err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())"

Start-Sleep -Seconds 5
Write-Host "=== PnP Sensor Devices ==="
Get-PnpDevice -Class Sensor -ErrorAction SilentlyContinue | Format-Table -AutoSize Status,FriendlyName,InstanceId
Write-Host "=== PnP TB710FU HID Device ==="
Get-PnpDevice -Class HIDClass -ErrorAction SilentlyContinue | Where-Object { $_.FriendlyName -like '*TB710FU*' -or $_.InstanceId -like '*17EF*' -or $_.InstanceId -like '*TB710SENSORS*' } | Format-Table -AutoSize Status,FriendlyName,InstanceId
Write-Host "=== LIDACTION ==="
powercfg /q SCHEME_CURRENT SUB_BUTTONS LIDACTION | Out-Host
Write-Host "=== C:\Windows\tb710sensors.log ==="
if (Test-Path 'C:\Windows\tb710sensors.log') {
    Get-Content 'C:\Windows\tb710sensors.log' -Tail 50
} else {
    Write-Host "(log file not created yet)"
}
