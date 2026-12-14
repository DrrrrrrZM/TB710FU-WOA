param(
    [string]$Src = $PSScriptRoot,
    [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TbCamRootDev {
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

$HwId = 'ROOT\TB710CAM'
$CamClassGuid = [Guid]'ca3e7ab9-b4c3-4ae6-8251-579ef933890f'

if ($Uninstall) {
    Write-Host "Uninstalling tb710cam..."
    Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like 'ROOT\CAMERA\*' -or ($_.HardwareID -contains $HwId) } | ForEach-Object {
        pnputil /remove-device $_.InstanceId | Out-Host
    }
    foreach ($blk in ((pnputil /enum-drivers | Out-String) -split "(?:\r?\n){2,}")) {
        if ($blk -match 'tb710cam\.inf' -and $blk -match '(oem\d+\.inf)') {
            pnputil /delete-driver $Matches[1] /uninstall /force | Out-Host
        }
    }
    return
}

$SysPath = Join-Path $Src 'tb710cam.sys'
$InfPath = Join-Path $Src 'tb710cam.inf'
if (-not (Test-Path $SysPath) -or -not (Test-Path $InfPath)) { throw "Missing tb710cam.sys or tb710cam.inf" }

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

$PkgDir = Join-Path $env:TEMP 'tb710cam_pkg'
if (Test-Path $PkgDir) { Remove-Item -Recurse -Force $PkgDir }
New-Item -ItemType Directory -Force -Path $PkgDir | Out-Null
Copy-Item -LiteralPath $SysPath -Destination (Join-Path $PkgDir 'tb710cam.sys') -Force
Copy-Item -LiteralPath $InfPath -Destination (Join-Path $PkgDir 'tb710cam.inf') -Force
$PkgSys = Join-Path $PkgDir 'tb710cam.sys'
$PkgInf = Join-Path $PkgDir 'tb710cam.inf'
$PkgCat = Join-Path $PkgDir 'tb710cam.cat'

$sig = Set-AuthenticodeSignature -FilePath $PkgSys -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed tb710cam.sys: $($sig.Status)"
New-FileCatalog -Path $PkgDir -CatalogFilePath $PkgCat -CatalogVersion 2 | Out-Null
$sigCat = Set-AuthenticodeSignature -FilePath $PkgCat -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed tb710cam.cat: $($sigCat.Status)"

$existing = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
    ($_.HardwareID -contains $HwId) -or ($_.FriendlyName -like '*TB710FU SM8650 CAMSS*')
} | Select-Object -First 1

if (-not $existing) {
    Write-Host "Creating root-enumerated device node $HwId..."
    $hSet = [TbCamRootDev]::SetupDiCreateDeviceInfoList([ref]$CamClassGuid, [IntPtr]::Zero)
    if ($hSet -eq [IntPtr](-1)) { throw "SetupDiCreateDeviceInfoList failed" }
    try {
        $devData = New-Object TbCamRootDev+SP_DEVINFO_DATA
        $devData.cbSize = [uint32][Runtime.InteropServices.Marshal]::SizeOf($devData)
        $ok = [TbCamRootDev]::SetupDiCreateDeviceInfoW($hSet, 'Camera', [ref]$CamClassGuid, 'TB710FU SM8650 CAMSS Front & Rear Camera', [IntPtr]::Zero, 1, [ref]$devData)
        if (-not $ok) { throw "SetupDiCreateDeviceInfoW failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        $hwBytes = [Text.Encoding]::Unicode.GetBytes($HwId + "`0`0")
        $ok = [TbCamRootDev]::SetupDiSetDeviceRegistryPropertyW($hSet, [ref]$devData, 1, $hwBytes, [uint32]$hwBytes.Length)
        if (-not $ok) { throw "SetupDiSetDeviceRegistryPropertyW failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        $ok = [TbCamRootDev]::SetupDiCallClassInstaller(0x19, $hSet, [ref]$devData)
        if (-not $ok) { throw "SetupDiCallClassInstaller failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        Write-Host "Created ROOT\TB710CAM devnode."
    } finally {
        [void][TbCamRootDev]::SetupDiDestroyDeviceInfoList($hSet)
    }
} else {
    Write-Host "Existing device found: $($existing.InstanceId) Status=$($existing.Status)"
}

pnputil /add-driver $PkgInf | Out-Host
$reboot = $false
$ok = [TbCamRootDev]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $HwId, $PkgInf, 1, [ref]$reboot)
Write-Host "UpdateDriverForPlugAndPlayDevicesW: ok=$ok reboot=$reboot err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())"

Start-Sleep -Seconds 6
Write-Host "=== PnP Camera Devices ==="
Get-PnpDevice -Class Camera -ErrorAction SilentlyContinue | Format-Table -AutoSize Status,FriendlyName,InstanceId
Write-Host "=== tb710_cam.log ==="
if (Test-Path 'C:\Users\Public\tb710_cam.log') { Get-Content 'C:\Users\Public\tb710_cam.log' } else { Write-Host '(no tb710_cam.log yet)' }
Write-Host "=== tb710_cam_stream.log ==="
if (Test-Path 'C:\Users\Public\tb710_cam_stream.log') { Get-Content 'C:\Users\Public\tb710_cam_stream.log' } else { Write-Host '(no tb710_cam_stream.log yet)' }
