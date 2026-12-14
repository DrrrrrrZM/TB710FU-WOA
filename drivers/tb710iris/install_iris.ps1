param(
    [string]$Src = $PSScriptRoot,
    [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class TbIrisRootDev {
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

$HwId = 'ROOT\QCOMIRIS'
$MediaClassGuid = [Guid]'4d36e96c-e325-11ce-bfc1-08002be10318'

if ($Uninstall) {
    Write-Host "Uninstalling QcomIris..."
    if (Test-Path 'C:\Windows\System32\WinQcomIrisMft.dll') {
        & regsvr32.exe /u /s 'C:\Windows\System32\WinQcomIrisMft.dll'
    }
    if (Test-Path 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll') {
        & C:\Windows\SysWOW64\regsvr32.exe /u /s 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll'
    }
    Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
        ($_.HardwareID -contains $HwId) -or ($_.FriendlyName -like '*QcomIris*') -or ($_.FriendlyName -like '*Iris v3*')
    } | ForEach-Object {
        pnputil /remove-device $_.InstanceId | Out-Host
    }
    foreach ($blk in ((pnputil /enum-drivers | Out-String) -split "(?:\r?\n){2,}")) {
        if ($blk -match 'qcomiris\.inf' -and $blk -match '(oem\d+\.inf)') {
            pnputil /delete-driver $Matches[1] /uninstall /force | Out-Host
        }
    }
    return
}

foreach ($f in @('QcomIris.sys', 'QcomIris.inf', 'WinQcomIrisMft.dll', 'WinQcomIrisMft_x86.dll', 'vpu33_4v.mbn')) {
    if (-not (Test-Path (Join-Path $Src $f))) { throw "Missing $f in $Src" }
}

# 1. Deploy signed SM8650 VPU3.3 firmware
$FwDir = 'C:\Windows\System32\drivers\tb710iris'
New-Item -ItemType Directory -Force -Path $FwDir | Out-Null
Copy-Item -LiteralPath (Join-Path $Src 'vpu33_4v.mbn') -Destination (Join-Path $FwDir 'vpu33_4v.mbn') -Force
Write-Host "Firmware deployed: $FwDir\vpu33_4v.mbn ($((Get-Item (Join-Path $FwDir 'vpu33_4v.mbn')).Length) bytes)"

# 2. Sign driver + MFTs + catalog with TB710FU test cert
$CertName = 'CN=TB710FU-WOA-TestSign'
$cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq $CertName -and $_.HasPrivateKey } | Select-Object -First 1
if (-not $cert) { throw "Missing certificate $CertName in Cert:\LocalMachine\My" }

$PkgDir = Join-Path $env:TEMP 'tb710iris_pkg'
if (Test-Path $PkgDir) { Remove-Item -Recurse -Force $PkgDir }
New-Item -ItemType Directory -Force -Path $PkgDir | Out-Null
foreach ($f in @('QcomIris.sys', 'QcomIris.inf', 'WinQcomIrisMft.dll', 'WinQcomIrisMft_x86.dll')) {
    Copy-Item -LiteralPath (Join-Path $Src $f) -Destination (Join-Path $PkgDir $f) -Force
}

foreach ($bin in @('QcomIris.sys', 'WinQcomIrisMft.dll', 'WinQcomIrisMft_x86.dll')) {
    $sig = Set-AuthenticodeSignature -FilePath (Join-Path $PkgDir $bin) -Certificate $cert -HashAlgorithm SHA256
    Write-Host "Signed ${bin}: $($sig.Status)"
    if ($sig.Status -ne 'Valid') { throw "Failed to sign $bin ($($sig.Status))" }
}

$PkgCat = Join-Path $PkgDir 'QcomIris.cat'
New-FileCatalog -Path $PkgDir -CatalogFilePath $PkgCat -CatalogVersion 2 | Out-Null
$sigCat = Set-AuthenticodeSignature -FilePath $PkgCat -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed QcomIris.cat: $($sigCat.Status)"
if ($sigCat.Status -ne 'Valid') { throw "Failed to sign QcomIris.cat ($($sigCat.Status))" }

# 3. Create ROOT\QCOMIRIS device node if not present
$existing = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
    ($_.HardwareID -contains $HwId) -or ($_.InstanceId -like 'ACPI\TB710VPU\*')
} | Select-Object -First 1

$TargetHwId = $HwId
if ($existing -and $existing.InstanceId -like 'ACPI\TB710VPU\*') {
    $TargetHwId = 'ACPI\TB710VPU'
    Write-Host "Using ACPI device: $($existing.InstanceId)"
} elseif (-not $existing) {
    Write-Host "Creating root-enumerated device node $HwId..."
    $hSet = [TbIrisRootDev]::SetupDiCreateDeviceInfoList([ref]$MediaClassGuid, [IntPtr]::Zero)
    if ($hSet -eq [IntPtr](-1)) { throw "SetupDiCreateDeviceInfoList failed" }
    try {
        $devData = New-Object TbIrisRootDev+SP_DEVINFO_DATA
        $devData.cbSize = [uint32][Runtime.InteropServices.Marshal]::SizeOf($devData)
        $ok = [TbIrisRootDev]::SetupDiCreateDeviceInfoW($hSet, 'MEDIA', [ref]$MediaClassGuid, 'Qualcomm SM8650 Iris v3.3 Hardware Video Decoder & Encoder', [IntPtr]::Zero, 1, [ref]$devData)
        if (-not $ok) { throw "SetupDiCreateDeviceInfoW failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        $hwBytes = [Text.Encoding]::Unicode.GetBytes($HwId + "`0`0")
        $ok = [TbIrisRootDev]::SetupDiSetDeviceRegistryPropertyW($hSet, [ref]$devData, 1, $hwBytes, [uint32]$hwBytes.Length)
        if (-not $ok) { throw "SetupDiSetDeviceRegistryPropertyW failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        $ok = [TbIrisRootDev]::SetupDiCallClassInstaller(0x19, $hSet, [ref]$devData)
        if (-not $ok) { throw "SetupDiCallClassInstaller failed: $([Runtime.InteropServices.Marshal]::GetLastWin32Error())" }
        Write-Host "Created $HwId devnode."
    } finally {
        [void][TbIrisRootDev]::SetupDiDestroyDeviceInfoList($hSet)
    }
} else {
    Write-Host "Existing device found: $($existing.InstanceId) Status=$($existing.Status)"
}

# 4. Install signed driver package
$PkgInf = Join-Path $PkgDir 'QcomIris.inf'
pnputil /add-driver $PkgInf | Out-Host
$reboot = $false
$ok = [TbIrisRootDev]::UpdateDriverForPlugAndPlayDevicesW([IntPtr]::Zero, $TargetHwId, $PkgInf, 1, [ref]$reboot)
Write-Host "UpdateDriverForPlugAndPlayDevicesW($TargetHwId): ok=$ok reboot=$reboot err=$([Runtime.InteropServices.Marshal]::GetLastWin32Error())"

# 5. INF CopyFiles already installed WinQcomIrisMft.dll (System32) & WinQcomIrisMft_x86.dll (SysWOW64)
#    under PnpLockdown=1; register both 64-bit ARM64X & 32-bit x86 COM/MFTs.
if (-not (Test-Path 'C:\Windows\System32\WinQcomIrisMft.dll')) {
    Copy-Item -LiteralPath (Join-Path $PkgDir 'WinQcomIrisMft.dll') -Destination 'C:\Windows\System32\WinQcomIrisMft.dll' -Force
}
if (-not (Test-Path 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll')) {
    Copy-Item -LiteralPath (Join-Path $PkgDir 'WinQcomIrisMft_x86.dll') -Destination 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll' -Force
}

$p64 = Start-Process -FilePath 'C:\Windows\System32\regsvr32.exe' -ArgumentList '/s', 'C:\Windows\System32\WinQcomIrisMft.dll' -Wait -PassThru
$p32 = Start-Process -FilePath 'C:\Windows\SysWOW64\regsvr32.exe' -ArgumentList '/s', 'C:\Windows\SysWOW64\WinQcomIrisMft_x86.dll' -Wait -PassThru
Write-Host "regsvr32 64-bit (ARM64X) exit=$($p64.ExitCode), 32-bit (x86) exit=$($p32.ExitCode)"

Start-Sleep -Seconds 2
Write-Host "=== PnP Device Status ==="
Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object {
    ($_.HardwareID -contains $TargetHwId) -or ($_.FriendlyName -like '*Iris v3*')
} | Format-Table -AutoSize Status, Class, FriendlyName, InstanceId

Write-Host "=== C:\Users\Public\tb710_iris.log ==="
if (Test-Path 'C:\Users\Public\tb710_iris.log') {
    Get-Content 'C:\Users\Public\tb710_iris.log'
} else {
    Write-Host '(no tb710_iris.log yet)'
}
