#Requires -Version 5.1
# tb710pogo root+VHF installer for Windows 11 ARM64 on TB710FU.
# Run elevated on the tablet.  The package is unsigned until this script
# verifies SHA256SUMS.txt, test-signs the ARM64 .sys with the local test
# certificate, creates and signs tb710pogo.cat, stages it, creates
# ROOT\TB710POGO if needed, then binds the package.

[CmdletBinding()]
param(
    [switch]$NoPrompt
)

$ErrorActionPreference = 'Stop'
try { & "$env:SystemRoot\System32\chcp.com" 65001 | Out-Null } catch {}
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)

function Log([string]$Message, [string]$Color = 'White') {
    Write-Host ("[{0}] {1}" -f (Get-Date -Format 'HH:mm:ss'), $Message) -ForegroundColor $Color
}

function Run-Native([string]$Exe, [string[]]$ArgsList) {
    $old = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $out = (& $Exe @ArgsList 2>&1 | Out-String)
        return [pscustomobject]@{ Code = $LASTEXITCODE; Out = $out.Trim() }
    } finally {
        $ErrorActionPreference = $old
    }
}

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    if ($NoPrompt) { throw 'Administrator PowerShell is required.' }
    Log 'Administrator rights are required; relaunching elevated...' 'Yellow'
    $proc = Start-Process -FilePath 'powershell.exe' -Verb RunAs -PassThru -Wait -ArgumentList @(
        '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', "`"$PSCommandPath`"", '-NoPrompt'
    )
    exit $proc.ExitCode
}

$Src       = $PSScriptRoot
$SysPath   = Join-Path $Src 'tb710pogo.sys'
$InfPath   = Join-Path $Src 'tb710pogo.inf'
$SumPath   = Join-Path $Src 'SHA256SUMS.txt'
$DevLog    = Join-Path $env:SystemRoot 'tb710pogo.log'
$Hwid      = 'ROOT\TB710POGO'
$DevName   = 'TB710POGO'
$HidClass  = [Guid]'745a17a0-74d3-11d0-b6fe-00a0c90f57da'

try {
    Log '=== TB710FU Pogo root+VHF driver install ===' 'Cyan'
    if ($env:PROCESSOR_ARCHITECTURE -ne 'ARM64') {
        throw "This package is ARM64 only; current PROCESSOR_ARCHITECTURE=$env:PROCESSOR_ARCHITECTURE"
    }
    foreach ($f in @($SysPath, $InfPath, $SumPath)) {
        if (-not (Test-Path -LiteralPath $f -PathType Leaf)) { throw "Missing package file: $f" }
    }

    # ---------------------------------------------------------- 1. hashes
    Log 'Verifying package SHA256 hashes...'
    $verified = 0
    foreach ($line in Get-Content -LiteralPath $SumPath) {
        if ($line -notmatch '^\s*([0-9A-Fa-f]{64})\s+\*?(.+?)\s*$') { continue }
        $want = $Matches[1].ToLowerInvariant()
        $rel  = $Matches[2].Trim()
        $file = Join-Path $Src $rel
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "SHA256SUMS file missing: $rel" }
        $got = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($got -ne $want) { throw "SHA256 mismatch for $rel (want $want got $got)" }
        $verified++
        Log ("  OK  {0}  {1}" -f $want.Substring(0,16), $rel)
    }
    if ($verified -eq 0) { throw 'SHA256SUMS.txt contained no usable entries.' }

    # --------------------------------------------------- 2. test signing
    Log 'Checking test-signing boot option...'
    $bcd = Run-Native 'bcdedit.exe' @('/enum', '{current}')
    if ($bcd.Code -ne 0) {
        Log "WARNING: bcdedit failed (rc=$($bcd.Code)); cannot confirm testsigning is on" 'Yellow'
    } elseif ([string]::IsNullOrWhiteSpace($bcd.Out)) {
        # Some ARM64 Windows images return rc=0 with empty output here even when
        # testsigning is enabled. Do not turn an unreadable BCD answer into a
        # false "testsigning off" failure; the signing and PnP steps below are
        # the real gate.
        Log 'WARNING: bcdedit returned no output; cannot read the testsigning flag. Continuing.' 'Yellow'
    } elseif ($bcd.Out -match '(?im)^\s*(?:testsigning|测试签名|測試簽名)\s*[:=]?\s*(?:No|Off|False|否|0)\s*$') {
        throw 'Windows test signing is not enabled. Enable it (bcdedit /set testsigning on) and reboot first.'
    } elseif ($bcd.Out -match '(?im)^\s*(?:testsigning|测试签名|測試簽名)\s*[:=]?\s*(?:Yes|On|True|是|1)\s*$') {
        Log 'testsigning: enabled'
    } else {
        Log 'WARNING: bcdedit output had no recognized testsigning line; continuing anyway.' 'Yellow'
        Log $bcd.Out
    }

    $certSubjects = @('CN=TB710FU-WOA-TestSign', 'CN=TB710FU WoA Test Signing')
    $cert = $null
    foreach ($subject in $certSubjects) {
        $cand = Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue |
            Where-Object {
                $_.Subject -eq $subject -and $_.HasPrivateKey -and
                ($_.EnhancedKeyUsageList.ObjectId.Value -contains '1.3.6.1.5.5.7.3.3')
            } | Select-Object -First 1
        if ($cand) { $cert = $cand; break }
    }
    if (-not $cert) {
        Log 'No existing TB710FU test code-signing certificate found; creating one in LocalMachine\My...' 'Yellow'
        $cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject 'CN=TB710FU-WOA-TestSign' `
            -CertStoreLocation 'Cert:\LocalMachine\My' -KeyUsage DigitalSignature `
            -NotAfter (Get-Date).AddYears(5)
    }
    if (-not $cert.HasPrivateKey) { throw 'Test certificate has no private key.' }
    $cerPath = Join-Path $env:TEMP 'tb710pogo_testsign.cer'
    [IO.File]::WriteAllBytes($cerPath, $cert.Export(
        [Security.Cryptography.X509Certificates.X509ContentType]::Cert))
    foreach ($store in @('Root', 'TrustedPublisher')) {
        $trusted = Get-ChildItem "Cert:\LocalMachine\$store" -ErrorAction SilentlyContinue |
            Where-Object { $_.Thumbprint -eq $cert.Thumbprint }
        if (-not $trusted) {
            $r = Run-Native 'certutil.exe' @('-addstore', '-f', $store, $cerPath)
            if ($r.Code -ne 0) { Log "WARNING: could not add cert to LocalMachine\$store" 'Yellow' }
        }
    }
    Remove-Item -LiteralPath $cerPath -Force -ErrorAction SilentlyContinue
    Log "signing certificate: $($cert.Subject) thumbprint=$($cert.Thumbprint)"

    # ------------------------------------------ 3. stage + sign sys + cat
    $Stage = Join-Path $env:TEMP 'tb710pogo_pkg'
    if (Test-Path -LiteralPath $Stage) { Remove-Item -LiteralPath $Stage -Recurse -Force }
    New-Item -ItemType Directory -Path $Stage -Force | Out-Null
    Copy-Item -LiteralPath $SysPath -Destination (Join-Path $Stage 'tb710pogo.sys') -Force
    Copy-Item -LiteralPath $InfPath -Destination (Join-Path $Stage 'tb710pogo.inf') -Force
    $StageSys = Join-Path $Stage 'tb710pogo.sys'
    $StageInf = Join-Path $Stage 'tb710pogo.inf'
    $StageCat = Join-Path $Stage 'tb710pogo.cat'

    $sig = Set-AuthenticodeSignature -FilePath $StageSys -Certificate $cert -HashAlgorithm SHA256
    if ($sig.Status -ne 'Valid') { throw "Could not sign tb710pogo.sys: $($sig.Status) $($sig.StatusMessage)" }
    New-FileCatalog -Path $Stage -CatalogFilePath $StageCat -CatalogVersion 2 | Out-Null
    $catSig = Set-AuthenticodeSignature -FilePath $StageCat -Certificate $cert -HashAlgorithm SHA256
    if ($catSig.Status -ne 'Valid') { throw "Could not sign tb710pogo.cat: $($catSig.Status) $($catSig.StatusMessage)" }
    Log "signed sys and catalog in $Stage"
    Get-AuthenticodeSignature $StageSys, $StageCat |
        ForEach-Object { Log "  $($_.Status)  $(Split-Path $_.Path -Leaf)  signer=$($_.SignerCertificate.Subject)" }

    # ------------------------------------- 4. create ROOT\TB710POGO node
    if (-not ('Tb710PogoSetupDi' -as [type])) {
        Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class Tb710PogoSetupDi
{
    [StructLayout(LayoutKind.Sequential)]
    public struct SP_DEVINFO_DATA { public int cbSize; public Guid ClassGuid; public int DevInst; public IntPtr Reserved; }

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid g, IntPtr h);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool SetupDiCreateDeviceInfoW(IntPtr set, string name, ref Guid g, string desc,
        IntPtr h, uint flags, ref SP_DEVINFO_DATA d);

    [DllImport("setupapi.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr set, ref SP_DEVINFO_DATA d,
        uint prop, byte[] buf, int len);

    [DllImport("setupapi.dll", SetLastError = true)]
    static extern bool SetupDiCallClassInstaller(uint fn, IntPtr set, ref SP_DEVINFO_DATA d);

    [DllImport("setupapi.dll", SetLastError = true)]
    static extern bool SetupDiDestroyDeviceInfoList(IntPtr set);

    [DllImport("newdev.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    public static extern bool UpdateDriverForPlugAndPlayDevicesW(IntPtr hwnd, string hwid,
        string inf, uint flags, out bool reboot);

    const uint DIF_REGISTERDEVICE = 0x00000019;
    const uint SPDRP_HARDWAREID = 0x00000001;

    public static int CreateRootDevice(string devName, string hwid, string description, Guid classGuid)
    {
        Guid g = classGuid;
        IntPtr set = SetupDiCreateDeviceInfoList(ref g, IntPtr.Zero);
        if (set == IntPtr.Zero) return -1000000 - Marshal.GetLastWin32Error();
        SP_DEVINFO_DATA d = new SP_DEVINFO_DATA();
        d.cbSize = Marshal.SizeOf(typeof(SP_DEVINFO_DATA));
        try
        {
            if (!SetupDiCreateDeviceInfoW(set, devName, ref g, description, IntPtr.Zero,
                    0x00000001, ref d))
                return -1000001 - Marshal.GetLastWin32Error();
            byte[] hw = Encoding.Unicode.GetBytes(hwid + "\0\0");
            if (!SetupDiSetDeviceRegistryPropertyW(set, ref d, SPDRP_HARDWAREID, hw, hw.Length))
                return -1000002 - Marshal.GetLastWin32Error();
            if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, set, ref d))
                return -1000003 - Marshal.GetLastWin32Error();
            return 0;
        }
        finally { SetupDiDestroyDeviceInfoList(set); }
    }
}
'@
    }

    $existing = @(Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -like 'ROOT\TB710POGO*' })
    if ($existing.Count -gt 0) {
        Log "Root devnode already exists: $($existing[0].InstanceId) status=$($existing[0].Status)"
    } else {
        Log 'Creating root devnode ROOT\TB710POGO...'
        $rc = [Tb710PogoSetupDi]::CreateRootDevice($DevName, $Hwid,
            'TB710FU Pogo Keyboard and Precision Touchpad (UART/VHF)', $HidClass)
        if ($rc -ne 0) { throw "CreateRootDevice failed: $rc (step-tagged Win32 error)" }
        Log 'Root devnode created.'
    }

    # ------------------------------------- 5. pnputil + forced binding
    Log 'pnputil /add-driver ... /install'
    $pnp = Run-Native 'pnputil.exe' @('/add-driver', $StageInf, '/install')
    Log $pnp.Out
    Log "pnputil exit code: $($pnp.Code)"
    if ($pnp.Code -ne 0) { Log 'pnputil returned non-zero; forcing the exact hardware ID binding next.' 'Yellow' }

    $reboot = $false
    $ok = [Tb710PogoSetupDi]::UpdateDriverForPlugAndPlayDevicesW(
        [IntPtr]::Zero, $Hwid, $StageInf, 5, [ref]$reboot)
    $bindErr = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
    Log "force bind ok=$ok win32=$bindErr reboot=$reboot"
    if (-not $ok -and $pnp.Code -ne 0) { throw 'Both pnputil install and forced binding failed.' }

    Start-Sleep -Seconds 4

    # ------------------------------------------------ 6. diagnostics
    Log '--- service ---'
    $svc = Run-Native 'sc.exe' @('query', 'tb710pogo')
    Log $svc.Out
    Log '--- Pogo root device ---'
    Get-PnpDevice -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -like 'ROOT\TB710POGO*' } |
        Format-Table Status, Problem, Class, FriendlyName, InstanceId -AutoSize |
        Out-String | Write-Host
    Log '--- HID children VID_17EF PID_61BA ---'
    $children = @(Get-PnpDevice -Class HIDClass -ErrorAction SilentlyContinue |
        Where-Object { $_.InstanceId -like '*VID_17EF*PID_61BA*' -or $_.FriendlyName -like '*Pogo*' })
    if ($children.Count -gt 0) {
        $children | Format-Table Status, Problem, FriendlyName, InstanceId -AutoSize |
            Out-String | Write-Host
    } else {
        Log 'No HID children with VID_17EF/PID_61BA are visible yet.' 'Yellow'
    }
    Log '--- driver log tail ---'
    if (Test-Path -LiteralPath $DevLog) {
        Get-Content -LiteralPath $DevLog -Tail 50
    } else {
        Log "No driver log at $DevLog yet. The device is present, but the worker may not have started or C:\\Windows was not writable." 'Yellow'
    }

    Log 'Install finished. Check for HID keyboard, consumer, and Precision Touch Pad children, then reboot if a VHF child was not created yet.' 'Green'
} catch {
    Write-Host ("INSTALL FAILED: {0}" -f $_.Exception.Message) -ForegroundColor Red
    exit 1
}
