#Requires -RunAsAdministrator
param(
    [string]$Src = $PSScriptRoot,
    [switch]$Uninstall
)

# Same install machinery as tb710batt/install_batt.ps1 (test-sign + catalog + root devnode),
# retargeted at the MEDIA class device Root\TB710AUDIO.
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;

public static class TbRootDev {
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

$HwId = 'ROOT\TB710AUDIO'
$MediaClassGuid = [Guid]'4d36e96c-e325-11ce-bfc1-08002be10318'

if ($Uninstall) {
    Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ROOT\TB710AUDIO\*' } | ForEach-Object {
        pnputil /remove-device $_.InstanceId | Out-Host
    }
    return
}

$SysPath = Join-Path $Src 'tb710audio.sys'
$InfPath = Join-Path $Src 'tb710audio.inf'
if (-not (Test-Path $SysPath) -or -not (Test-Path $InfPath)) {
    throw "Missing tb710audio.sys or tb710audio.inf in $Src"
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

$PkgDir = Join-Path $env:TEMP 'tb710audio_pkg'
if (Test-Path $PkgDir) { Remove-Item -Recurse -Force $PkgDir }
New-Item -ItemType Directory -Force -Path $PkgDir | Out-Null
Copy-Item -LiteralPath $SysPath -Destination (Join-Path $PkgDir 'tb710audio.sys') -Force
Copy-Item -LiteralPath $InfPath -Destination (Join-Path $PkgDir 'tb710audio.inf') -Force
$PkgSys = Join-Path $PkgDir 'tb710audio.sys'
$PkgInf = Join-Path $PkgDir 'tb710audio.inf'
$PkgCat = Join-Path $PkgDir 'tb710audio.cat'

$sig = Set-AuthenticodeSignature -FilePath $PkgSys -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed tb710audio.sys: $($sig.Status)"
New-FileCatalog -Path $PkgDir -CatalogFilePath $PkgCat -CatalogVersion 2 | Out-Null
$sigCat = Set-AuthenticodeSignature -FilePath $PkgCat -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed tb710audio.cat: $($sigCat.Status)"

$existing = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
    ($_.HardwareID -contains $HwId) -or ($_.FriendlyName -like '*TB710FU Speakers*')
} | Select-Object -First 1

if (-not $existing) {
    Write-Host "Creating root-enumerated device node $HwId..."
    $hSet = [TbRootDev]::SetupDiCreateDeviceInfoList([ref]$MediaClassGuid, [IntPtr]::Zero)
    if ($hSet -eq [IntPtr](-1)) { throw "SetupDiCreateDeviceInfoList failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
    try {
        $devData = New-Object TbRootDev+SP_DEVINFO_DATA
        $devData.cbSize = [uint32][Runtime.InteropServices.Marshal]::SizeOf($devData)
        $ok = [TbRootDev]::SetupDiCreateDeviceInfoW($hSet, 'Media', [ref]$MediaClassGuid, 'TB710FU Audio', [IntPtr]::Zero, 1, [ref]$devData)
        if (-not $ok) { throw "SetupDiCreateDeviceInfoW failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        $hwBytes = [Text.Encoding]::Unicode.GetBytes($HwId + "`0`0")
        $ok = [TbRootDev]::SetupDiSetDeviceRegistryPropertyW($hSet, [ref]$devData, 1, $hwBytes, [uint32]$hwBytes.Length)
        if (-not $ok) { throw "SetupDiSetDeviceRegistryPropertyW failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        $ok = [TbRootDev]::SetupDiCallClassInstaller(0x19, $hSet, [ref]$devData) # DIF_REGISTERDEVICE
        if (-not $ok) { throw "SetupDiCallClassInstaller failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        Write-Host "Created ROOT\TB710AUDIO devnode."
    } finally {
        [void][TbRootDev]::SetupDiDestroyDeviceInfoList($hSet)
    }
} else {
    Write-Host "Existing device found: $($existing.InstanceId) Status=$($existing.Status)"
}

pnputil /add-driver $PkgInf | Out-Host
$reboot = $false
$ok = [TbRootDev]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $HwId, $PkgInf, 1, [ref]$reboot)
Write-Host "UpdateDriverForPlugAndPlayDevicesW: ok=$ok reboot=$reboot err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())"

Start-Sleep -Seconds 3
Write-Host "=== MEDIA devices ==="
Get-PnpDevice -Class MEDIA -ErrorAction SilentlyContinue | Format-Table -AutoSize Status,FriendlyName,InstanceId
Write-Host "=== render endpoints ==="
Get-PnpDevice -Class AudioEndpoint -ErrorAction SilentlyContinue | Format-Table -AutoSize Status,FriendlyName
Write-Host "=== C:\Windows\tb710audio.log ==="
if (Test-Path 'C:\Windows\tb710audio.log') { Get-Content 'C:\Windows\tb710audio.log' } else { Write-Host "(log file not created yet)" }
