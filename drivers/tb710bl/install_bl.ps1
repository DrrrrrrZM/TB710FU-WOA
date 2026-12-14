#Requires -RunAsAdministrator
param(
    [string]$Src = $PSScriptRoot,
    [switch]$Uninstall
)

$ErrorActionPreference = 'Stop'

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class TbPnpFilter {
    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVINFO_DATA {
        public uint cbSize;
        public Guid ClassGuid;
        public uint DevInst;
        public IntPtr Reserved;
    }

    public const uint DIGCF_ALLCLASSES = 0x00000004;
    public const uint DIGCF_PRESENT    = 0x00000002;
    public const uint SPDRP_LOWERFILTERS = 0x00000012;

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern IntPtr SetupDiCreateDeviceInfoList(IntPtr ClassGuid, IntPtr hwndParent);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool SetupDiOpenDeviceInfoW(
        IntPtr DeviceInfoSet, string DeviceInstanceId, IntPtr hwndParent,
        uint OpenFlags, ref SP_DEVINFO_DATA DeviceInfoData);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool SetupDiSetDeviceRegistryPropertyW(
        IntPtr DeviceInfoSet, ref SP_DEVINFO_DATA DeviceInfoData,
        uint Property, byte[] PropertyBuffer, uint PropertyBufferSize);

    [DllImport("setupapi.dll", SetLastError = true)]
    public static extern bool SetupDiDestroyDeviceInfoList(IntPtr DeviceInfoSet);

    public static void SetLowerFilters(string instanceId, string[] filters) {
        IntPtr hSet = SetupDiCreateDeviceInfoList(IntPtr.Zero, IntPtr.Zero);
        if (hSet == (IntPtr)(-1))
            throw new Exception("SetupDiCreateDeviceInfoList failed: " + Marshal.GetLastWin32Error());
        try {
            var dev = new SP_DEVINFO_DATA();
            dev.cbSize = (uint)Marshal.SizeOf(dev);
            if (!SetupDiOpenDeviceInfoW(hSet, instanceId, IntPtr.Zero, 0, ref dev))
                throw new Exception("SetupDiOpenDeviceInfoW failed: " + Marshal.GetLastWin32Error());

            if (filters == null || filters.Length == 0) {
                if (!SetupDiSetDeviceRegistryPropertyW(hSet, ref dev, SPDRP_LOWERFILTERS, null, 0))
                    throw new Exception("Clear LowerFilters failed: " + Marshal.GetLastWin32Error());
            } else {
                var sb = new StringBuilder();
                foreach (var f in filters) {
                    if (!string.IsNullOrEmpty(f)) { sb.Append(f); sb.Append('\0'); }
                }
                sb.Append('\0');
                byte[] buf = Encoding.Unicode.GetBytes(sb.ToString());
                if (!SetupDiSetDeviceRegistryPropertyW(hSet, ref dev, SPDRP_LOWERFILTERS, buf, (uint)buf.Length))
                    throw new Exception("Set LowerFilters failed: " + Marshal.GetLastWin32Error());
            }
        } finally {
            SetupDiDestroyDeviceInfoList(hSet);
        }
    }
}
'@

$MonitorInstance = 'DISPLAY\DEFAULT_MONITOR\1&8713bca&0&UID0'
$EnumRegPath     = "HKLM:\SYSTEM\CurrentControlSet\Enum\$MonitorInstance"
$SvcName         = 'tb710bl'
$DriverDst       = 'C:\Windows\System32\drivers\tb710bl.sys'

$driverRel = (Get-ItemProperty -Path $EnumRegPath -Name 'Driver').Driver
$ClassRegPath = "HKLM:\SYSTEM\CurrentControlSet\Control\Class\$driverRel"
Write-Host "Target Monitor: $MonitorInstance -> Class: $ClassRegPath"

if ($Uninstall) {
    Write-Host "Uninstalling tb710bl..."
    $cur = @((Get-ItemProperty -Path $EnumRegPath -Name 'LowerFilters' -ErrorAction SilentlyContinue).LowerFilters | Where-Object { $_ -and $_ -ne $SvcName })
    [TbPnpFilter]::SetLowerFilters($MonitorInstance, [string[]]$cur)
    Remove-ItemProperty -Path $ClassRegPath -Name 'BrightnessControl' -ErrorAction SilentlyContinue
    pnputil /restart-device $MonitorInstance | Out-Host
    cmd /c "sc.exe delete $SvcName >nul 2>&1"
    Remove-Item $DriverDst -Force -ErrorAction SilentlyContinue
    Write-Host "Uninstalled tb710bl."
    return
}

$SysSrc = Join-Path $Src 'tb710bl.sys'
if (-not (Test-Path $SysSrc)) { throw "Missing $SysSrc" }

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

$WorkSys = Join-Path $env:TEMP 'tb710bl_signed.sys'
Copy-Item -LiteralPath $SysSrc -Destination $WorkSys -Force
$sig = Set-AuthenticodeSignature -FilePath $WorkSys -Certificate $cert -HashAlgorithm SHA256
Write-Host "Signed tb710bl.sys: $($sig.Status)"
if ($sig.Status -ne 'Valid') { throw "Authenticode signing failed: $($sig.Status)" }

$curLf = @((Get-ItemProperty -Path $EnumRegPath -Name 'LowerFilters' -ErrorAction SilentlyContinue).LowerFilters | Where-Object { $_ })
if (Test-Path $DriverDst) {
    # A loaded driver image can be renamed but not overwritten; restart-device below reloads the new image
    Get-ChildItem 'C:\Windows\System32\drivers\tb710bl.sys.old*' -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
    Move-Item -LiteralPath $DriverDst -Destination ("$DriverDst.old" + [DateTime]::Now.Ticks) -Force
}

Copy-Item -LiteralPath $WorkSys -Destination $DriverDst -Force

$svcReg = "HKLM:\SYSTEM\CurrentControlSet\Services\$SvcName"
if (-not (Test-Path $svcReg)) { New-Item -Path $svcReg -Force | Out-Null }
Set-ItemProperty -Path $svcReg -Name 'Type'         -Type DWord        -Value 1
Set-ItemProperty -Path $svcReg -Name 'Start'        -Type DWord        -Value 3
Set-ItemProperty -Path $svcReg -Name 'ErrorControl' -Type DWord        -Value 0
Set-ItemProperty -Path $svcReg -Name 'DisplayName'  -Type String       -Value 'Lenovo TB710FU Backlight Filter (Dual SY7758)'
Set-ItemProperty -Path $svcReg -Name 'ImagePath'    -Type ExpandString -Value 'system32\drivers\tb710bl.sys'

# Force monitor.sys to initialize brightness on BasicDisplay
Set-ItemProperty -Path $ClassRegPath -Name 'BrightnessControl' -Type DWord -Value 1

# Attach tb710bl as LowerFilter on UID0 via official SetupAPI SPDRP_LOWERFILTERS
if ($curLf -notcontains $SvcName) { $curLf += $SvcName }
[TbPnpFilter]::SetLowerFilters($MonitorInstance, [string[]]$curLf)
Write-Host "LowerFilters configured via SetupAPI: $($curLf -join ', ')"

Write-Host "Restarting monitor device $MonitorInstance..."
pnputil /restart-device $MonitorInstance | Out-Host
Start-Sleep -Seconds 1
Write-Host "Restarting DisplayEnhancementService & ShellHost to bind brightness slider..."
Restart-Service DisplayEnhancementService -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 1
Stop-Process -Name ShellHost -Force -ErrorAction SilentlyContinue
Start-Sleep -Seconds 2

Write-Host "=== Monitor PnP Device ==="
Get-PnpDevice -InstanceId $MonitorInstance | Format-Table -AutoSize Status,FriendlyName,InstanceId
Write-Host "=== Registry Verification ==="
Get-ItemProperty -Path $EnumRegPath | Format-List Service,LowerFilters
Get-ItemProperty -Path $ClassRegPath | Format-List DriverDesc,BrightnessControl
Write-Host "=== WmiMonitorBrightness ==="
Get-CimInstance -Namespace root\wmi -ClassName WmiMonitorBrightness -ErrorAction SilentlyContinue | Format-List Active,CurrentBrightness,Levels,InstanceName
Write-Host "=== C:\Windows\tb710bl.log ==="
if (Test-Path 'C:\Windows\tb710bl.log') {
    Get-Content 'C:\Windows\tb710bl.log'
} else {
    Write-Host "(tb710bl.log not created)"
}
