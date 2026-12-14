#!/usr/bin/env python3
"""Build TB710FU Stage-A direct-fastboot images (NO WinPE).

Outputs in /run/media/asus/Work/PadProGT/work/woa-direct-stage-a/:
  1. super_esp.img (~10.5 MiB sparse 4Kn FAT32): Mu UEFI + Windows Boot Manager
     + minimal UEFI BCD with sentinel GUIDs patched on-device by U-Boot woa_prep.
  2. win11_bootstrap_userdata.img (28 GiB 4Kn NTFS -> Android sparse): Win11
     ARM64 applied directly from install.wim, offline SYSTEM registry patched,
     unattend.xml (empty-password Administrator auto-login, skip OOBE), all 14
     TB710FU drivers, first-logon driver installer, and desktop golden-image
     sealing script (CompactOS + privacy clean + 1st-boot C: auto-extend).
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import uuid

ROOT = "/run/media/asus/Work/PadProGT"
WIM_PATH = os.path.join(ROOT, "work/woa-win11-stage/install.wim")
PKG_DIR = os.path.join(ROOT, "out-woa/tb710fu-woa-uefi-20261211")
OUT_DIR = os.path.join(ROOT, "work/woa-direct-stage-a")
USERDATA_START_LBA = 5105064

# Must match cmd/woa_prep.c sentinels exactly
SENTINEL_DISK = uuid.UUID("11111111-2222-3333-4444-555555555501")
SENTINEL_ESP = uuid.UUID("11111111-2222-3333-4444-555555555502")
SENTINEL_WIN = uuid.UUID("11111111-2222-3333-4444-555555555503")

BOOTMGR_GUID = "{9dea862c-5cdd-4e70-acc1-f32b344d4795}"
OSLOADER_GUID = "{b012b84d-c47c-4ed5-b722-c0c42163e569}"

UNATTEND_XML = r"""<?xml version="1.0" encoding="utf-8"?>
<unattend xmlns="urn:schemas-microsoft-com:unattend">
  <settings pass="specialize">
    <component name="Microsoft-Windows-Shell-Setup" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <ComputerName>TB710FU</ComputerName>
      <TimeZone>China Standard Time</TimeZone>
    </component>
    <component name="Microsoft-Windows-Deployment" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <RunSynchronous>
        <RunSynchronousCommand wcm:action="add">
          <Order>1</Order>
          <Path>cmd /c net user Administrator /active:yes</Path>
          <Description>Enable built-in Administrator</Description>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>2</Order>
          <Path>cmd /c net user Administrator ""</Path>
          <Description>Set empty password for Administrator</Description>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>3</Order>
          <Path>cmd /c net accounts /maxpwage:unlimited</Path>
          <Description>Never expire local account password</Description>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>4</Order>
          <Path>reg add HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\OOBE /v BypassNRO /t REG_DWORD /d 1 /f</Path>
          <Description>Bypass OOBE network requirement</Description>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>5</Order>
          <Path>reg add HKLM\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate\AU /v NoAutoUpdate /t REG_DWORD /d 1 /f</Path>
          <Description>Disable Windows Update AU</Description>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>6</Order>
          <Path>reg add HKLM\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate /v DoNotConnectToWindowsUpdateInternetLocations /t REG_DWORD /d 1 /f</Path>
          <Description>Block WU internet locations</Description>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>7</Order>
          <Path>cmd /c mkdir C:\Windows\Setup\Scripts &amp; copy /Y C:\TB710_DRIVERS\SetupComplete.cmd C:\Windows\Setup\Scripts\SetupComplete.cmd</Path>
          <Description>Stage SetupComplete.cmd for pre-desktop driver install</Description>
        </RunSynchronousCommand>
        <RunSynchronousCommand wcm:action="add">
          <Order>8</Order>
          <Path>reg add HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce /v TB710_StageA /t REG_SZ /d "C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\TB710_DRIVERS\STAGE_A_BOOTSTRAP.ps1" /f</Path>
          <Description>Register RunOnce driver bootstrap fallback</Description>
        </RunSynchronousCommand>
      </RunSynchronous>
    </component>
  </settings>
  <settings pass="oobeSystem">
    <component name="Microsoft-Windows-International-Core" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <InputLocale>0804:00000804</InputLocale>
      <SystemLocale>zh-CN</SystemLocale>
      <UILanguage>zh-CN</UILanguage>
      <UserLocale>zh-CN</UserLocale>
    </component>
    <component name="Microsoft-Windows-Shell-Setup" processorArchitecture="arm64" publicKeyToken="31bf3856ad364e35" language="neutral" versionScope="nonSxS" xmlns:wcm="http://schemas.microsoft.com/WMIConfig/2002/State" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
      <OOBE>
        <HideEULAPage>true</HideEULAPage>
        <HideLocalAccountScreen>true</HideLocalAccountScreen>
        <HideOEMRegistrationScreen>true</HideOEMRegistrationScreen>
        <HideOnlineAccountScreens>true</HideOnlineAccountScreens>
        <HideWirelessSetupInOOBE>true</HideWirelessSetupInOOBE>
        <ProtectYourPC>3</ProtectYourPC>
        <NetworkLocation>Work</NetworkLocation>
        <SkipMachineOOBE>true</SkipMachineOOBE>
        <SkipUserOOBE>true</SkipUserOOBE>
      </OOBE>
      <AutoLogon>
        <Enabled>true</Enabled>
        <LogonCount>999</LogonCount>
        <Username>Administrator</Username>
        <Password>
          <Value></Value>
          <PlainText>true</PlainText>
        </Password>
      </AutoLogon>
      <FirstLogonCommands>
        <SynchronousCommand wcm:action="add">
          <Order>1</Order>
          <CommandLine>C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\TB710_DRIVERS\STAGE_A_BOOTSTRAP.ps1</CommandLine>
          <Description>Install all 14 TB710FU drivers and prepare golden image</Description>
          <RequiresUserInput>false</RequiresUserInput>
        </SynchronousCommand>
      </FirstLogonCommands>
    </component>
  </settings>
</unattend>
"""

SETUPCOMPLETE_CMD = r"""@echo off
set "LOG=C:\Windows\TB710_SetupComplete.log"
echo === TB710FU SetupComplete Start %DATE% %TIME% === > "%LOG%"
if exist "C:\TB710_DRIVERS\STAGE_A_BOOTSTRAP.ps1" (
    C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile -ExecutionPolicy Bypass -File "C:\TB710_DRIVERS\STAGE_A_BOOTSTRAP.ps1" -FromSetupComplete >> "%LOG%" 2>&1
    echo STAGE_A_BOOTSTRAP exit=%ERRORLEVEL% >> "%LOG%"
)
echo === TB710FU SetupComplete Done %DATE% %TIME% === >> "%LOG%"
exit /b 0
"""

STAGE_A_BOOTSTRAP_PS1 = r"""#Requires -RunAsAdministrator
param([switch]$FromSetupComplete)
$ErrorActionPreference = 'Continue'
$Log = 'C:\Windows\TB710_StageA.log'
$DoneFlag = 'C:\Windows\TB710_StageA.done'
$DrvFlag = 'C:\Windows\TB710_DriversInstalled.flag'
$LockDir = 'C:\Windows\TB710_StageA.lock'

function Log([string]$m) {
    $line = '[{0}] {1}' -f (Get-Date -Format 'HH:mm:ss'), $m
    Write-Host $line
    Add-Content -LiteralPath $Log -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue
}

if (Test-Path $DoneFlag) { exit 0 }

# Atomic lock so SetupComplete / RunOnce / FirstLogonCommands never overlap
try {
    New-Item -ItemType Directory -Path $LockDir -ErrorAction Stop | Out-Null
} catch {
    Log "Another bootstrap instance is already running (FromSetupComplete=$FromSetupComplete), exiting."
    exit 0
}

try {
    if (-not $env:TEMP -or -not (Test-Path $env:TEMP)) { $env:TEMP = 'C:\Windows\Temp' }
    Log "=== TB710FU Stage-A Bootstrap Start (FromSetupComplete=$FromSetupComplete) ==="

    # Ensure empty-password Administrator auto-logon persists permanently
    cmd /c 'net user Administrator /active:yes' | Out-Null
    cmd /c 'net user Administrator ""' | Out-Null
    cmd /c 'net accounts /maxpwage:unlimited' | Out-Null
    $wl = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon'
    Set-ItemProperty -Path $wl -Name 'AutoAdminLogon' -Type String -Value '1'
    Set-ItemProperty -Path $wl -Name 'DefaultUserName' -Type String -Value 'Administrator'
    Set-ItemProperty -Path $wl -Name 'DefaultPassword' -Type String -Value ''
    Set-ItemProperty -Path $wl -Name 'DefaultDomainName' -Type String -Value ''
    Remove-ItemProperty -Path $wl -Name 'AutoLogonCount' -ErrorAction SilentlyContinue

    # Dynamically expand C: NTFS filesystem to fill the full userdata partition (128G/256G/512G)
    Log 'Expanding C: NTFS filesystem to full partition capacity...'
    "select volume C`r`nextend filesystem`r`n" | Set-Content -Path 'C:\Windows\Temp\tb710_ext_stagea.dp' -Encoding Ascii
    $dpOut = diskpart /s 'C:\Windows\Temp\tb710_ext_stagea.dp' 2>&1 | Out-String
    Log ($dpOut.Trim())
    Remove-Item -LiteralPath 'C:\Windows\Temp\tb710_ext_stagea.dp' -Force -ErrorAction SilentlyContinue

    # Disable unsupported S4 hibernate
    powercfg /h off 2>&1 | Out-Null

    # Install all 14 TB710FU drivers (only once)
    if (-not (Test-Path $DrvFlag)) {
        foreach ($s in @('PlugPlay','CryptSvc')) {
            Start-Service $s -ErrorAction SilentlyContinue
        }
        Log 'Running INSTALL_ALL_DRIVERS.ps1 ...'
        try {
            & 'C:\TB710_DRIVERS\INSTALL_ALL_DRIVERS.ps1' -NoRebootHint
            Log 'INSTALL_ALL_DRIVERS.ps1 completed.'
            Set-Content -Path $DrvFlag -Value (Get-Date -Format 'o') -Encoding Ascii
        } catch {
            Log "ERROR in INSTALL_ALL_DRIVERS.ps1: $_"
        }
    } else {
        Log 'Drivers already installed in SetupComplete; skipping duplicate install.'
    }

    # Place golden-image sealing shortcut on Public Desktop (always visible to Administrator)
    $pubDesk = 'C:\Users\Public\Desktop'
    if (-not (Test-Path $pubDesk)) { New-Item -ItemType Directory -Force -Path $pubDesk | Out-Null }
    Copy-Item -LiteralPath 'C:\TB710_DRIVERS\SEAL_AND_SHUTDOWN.bat' -Destination (Join-Path $pubDesk 'SEAL_AND_SHUTDOWN.bat') -Force
    Log 'Placed SEAL_AND_SHUTDOWN.bat on Public Desktop.'

    if ($FromSetupComplete) {
        # Do not force reboot inside SetupComplete; let Windows Setup finish cleanly,
        # then RunOnce will trigger the single post-driver reboot at first logon.
        Log 'SetupComplete phase finished cleanly; deferring reboot to RunOnce.'
    } elseif (Test-Path $DrvFlag) {
        Set-Content -Path $DoneFlag -Value (Get-Date -Format 'o') -Encoding Ascii
        Log 'Rebooting in 5 seconds so GPU/Wi-Fi/BT/Backlight/Sensors become fully active...'
        Start-Sleep -Seconds 5
        shutdown /r /t 0 /f
    } else {
        Log 'Drivers did not complete; NOT setting DoneFlag and skipping auto-reboot.'
    }
} finally {
    Remove-Item -LiteralPath $LockDir -Force -ErrorAction SilentlyContinue
}
"""

SEAL_AND_SHUTDOWN_BAT = """@echo off
echo ====================================================================
echo  TB710FU Golden Image Seal (CompactOS + Clean + Auto-Extend + Halt)
echo ====================================================================
echo.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "C:\\TB710_DRIVERS\\SEAL_GOLDEN_IMAGE.ps1"
if errorlevel 1 (
    echo [ERROR] Seal script returned an error. Check C:\\Windows\\TB710_Seal.log
    pause
)
"""

SEAL_GOLDEN_IMAGE_PS1 = r"""#Requires -RunAsAdministrator
$ErrorActionPreference = 'Continue'
$Log = 'C:\Windows\TB710_Seal.log'
function Log([string]$m) {
    $line = '[{0}] {1}' -f (Get-Date -Format 'HH:mm:ss'), $m
    Write-Host $line
    Add-Content -LiteralPath $Log -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue
}

Log '=== TB710FU Golden Image Seal Start ==='

# 1. Disable Windows Update & TrustedInstaller for release stability
Log '[1/7] Disabling Windows Update & TrustedInstaller...'
foreach ($svc in @('wuauserv','UsoSvc','WaaSMedicSvc','TrustedInstaller')) {
    cmd /c "sc.exe stop $svc >nul 2>&1"
    cmd /c "sc.exe config $svc start= disabled >nul 2>&1"
}

# 2. Re-assert empty-password Administrator permanent auto-logon
Log '[2/7] Enforcing empty-password Administrator auto-logon...'
cmd /c 'net user Administrator /active:yes' | Out-Null
cmd /c 'net user Administrator ""' | Out-Null
cmd /c 'net accounts /maxpwage:unlimited' | Out-Null
$wl = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon'
Set-ItemProperty -Path $wl -Name 'AutoAdminLogon' -Type String -Value '1'
Set-ItemProperty -Path $wl -Name 'DefaultUserName' -Type String -Value 'Administrator'
Set-ItemProperty -Path $wl -Name 'DefaultPassword' -Type String -Value ''
Set-ItemProperty -Path $wl -Name 'DefaultDomainName' -Type String -Value ''
Remove-ItemProperty -Path $wl -Name 'AutoLogonCount' -ErrorAction SilentlyContinue

# 3. Strip private key of test-signing cert (keep public cert in Root & TrustedPublisher)
Log '[3/7] Removing private key of test-signing cert from LocalMachine\My...'
Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq 'CN=TB710FU-WOA-TestSign' } | Remove-Item -Force -ErrorAction SilentlyContinue

# 4. Register one-time silent C: auto-extend task for 128G/256G/512G target tablets
Log '[4/7] Registering first-boot silent C: auto-extend task...'
$extScript = @'
$ErrorActionPreference = 'SilentlyContinue'
"select volume C`r`nextend filesystem`r`n" | Set-Content -Path 'C:\Windows\Temp\tb710_ext.dp' -Encoding Ascii
diskpart /s 'C:\Windows\Temp\tb710_ext.dp' | Out-Null
Remove-Item -LiteralPath 'C:\Windows\Temp\tb710_ext.dp' -Force -ErrorAction SilentlyContinue
schtasks /delete /tn "TB710_FirstBoot_ExtendC" /f | Out-Null
Remove-Item -LiteralPath 'C:\Windows\TB710_ExtendC.ps1' -Force -ErrorAction SilentlyContinue
'@
Set-Content -Path 'C:\Windows\TB710_ExtendC.ps1' -Value $extScript -Encoding UTF8
cmd /c 'schtasks /create /tn "TB710_FirstBoot_ExtendC" /tr "powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File C:\Windows\TB710_ExtendC.ps1" /sc ONSTART /ru SYSTEM /rl HIGHEST /f' | Out-Null

# 5. Enable CompactOS slimming
Log '[5/7] Running CompactOS compression (takes ~2-4 minutes)...'
compact /compactos:always | Out-Null
Log "CompactOS exit code: $LASTEXITCODE"

# 6. Privacy & temp cleanup (keep C:\TB710_DRIVERS\tb710sensors\fs which sensor driver needs!)
Log '[6/7] Cleaning logs, caches, Wi-Fi profiles, and sealing artifacts...'
cmd /c 'netsh wlan delete profile name=* >nul 2>&1'
Remove-Item -LiteralPath 'C:\Users\Administrator\Desktop\SEAL_AND_SHUTDOWN.bat' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\Users\Public\Desktop\SEAL_AND_SHUTDOWN.bat' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\Unattend.xml' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\Windows\Panther\unattend.xml' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\Windows\System32\Sysprep\unattend.xml' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\Windows\Setup\Scripts\SetupComplete.cmd' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\Windows\TB710_StageA.done' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\Windows\TB710_DriversInstalled.flag' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\TB710_DRIVERS\SetupComplete.cmd' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\TB710_DRIVERS\STAGE_A_BOOTSTRAP.ps1' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\TB710_DRIVERS\SEAL_GOLDEN_IMAGE.ps1' -Force -ErrorAction SilentlyContinue
Remove-Item -LiteralPath 'C:\TB710_DRIVERS\SEAL_AND_SHUTDOWN.bat' -Force -ErrorAction SilentlyContinue
Remove-Item -Path 'C:\Windows\Temp\*' -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -Path 'C:\Users\Administrator\AppData\Local\Temp\*' -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -Path 'C:\Windows\SoftwareDistribution\Download\*' -Recurse -Force -ErrorAction SilentlyContinue
Remove-Item -Path 'C:\Windows\Prefetch\*' -Force -ErrorAction SilentlyContinue
Remove-Item -Path 'C:\ProgramData\TB710Face\gallery.bin' -Force -ErrorAction SilentlyContinue
foreach ($ev in (wevtutil el 2>$null)) { wevtutil cl "$ev" 2>$null }

# Clear MountedDevices so target tablets bind C: cleanly regardless of disk GUID
Remove-Item -Path 'HKLM:\SYSTEM\MountedDevices' -Recurse -Force -ErrorAction SilentlyContinue
New-Item -Path 'HKLM:\SYSTEM\MountedDevices' -Force | Out-Null

# Disable fast startup / hiberboot so shutdown leaves NTFS 100% clean
powercfg /h off 2>&1 | Out-Null
Set-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Power' -Name 'HiberbootEnabled' -Type DWord -Value 0 -ErrorAction SilentlyContinue

Log '[7/7] Seal complete! Performing clean full shutdown in 3 seconds...'
Start-Sleep -Seconds 3
shutdown /s /t 0 /f
"""


def run(cmd, **kw):
    print("+", " ".join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, check=True, **kw)


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_utf8_bom_crlf(path: str, text: str):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    norm = text.replace("\r\n", "\n").replace("\r", "\n").replace("\n", "\r\n")
    with open(path, "wb") as f:
        f.write(b"\xef\xbb\xbf" + norm.encode("utf-8"))


def make_gpt_device(disk_guid: uuid.UUID, part_guid: uuid.UUID) -> bytes:
    """Build 88-byte (0x58) BcdDeviceElement for GPT QualifiedPartition."""
    buf = bytearray(0x58)
    struct.pack_into("<I", buf, 0x10, 6)     # DeviceType = QualifiedPartition
    struct.pack_into("<I", buf, 0x18, 0x48)  # Payload size = 72 bytes
    buf[0x20:0x30] = part_guid.bytes_le      # Partition unique GUID
    struct.pack_into("<I", buf, 0x34, 0)     # PartitionStyle = 0 (GPT)
    buf[0x38:0x48] = disk_guid.bytes_le      # Disk GUID
    return bytes(buf)


# Standard Windows BCD security descriptor (116 bytes, from Microsoft bcdedit store)
BCD_SD = bytes.fromhex(
    "0100048048000000580000000000000014000000020034000200000000001800"
    "1900060001020000000000052000000020020000000014003f000f0001010000"
    "0000000512000000010200000000000520000000200200000105000000000005"
    "150000005951b81766725d2564633b0bc1992100"
)


class HiveBuilder:
    """Minimal Windows REGF v1.3 hive builder with valid sk cell & 4KiB hbins."""

    def __init__(self):
        self.buf = bytearray()
        self.cur_hbin_start = 0
        self.sk_off = 0xFFFFFFFF
        self.nk_count = 0
        self._new_hbin()

    def _new_hbin(self):
        self.cur_hbin_start = len(self.buf)
        hdr = bytearray(32)
        struct.pack_into("<4sII", hdr, 0, b"hbin", self.cur_hbin_start, 4096)
        self.buf.extend(hdr)

    def _finish_hbin(self):
        used = len(self.buf) - self.cur_hbin_start
        rem = 4096 - used
        if rem > 0:
            assert rem >= 4
            self.buf.extend(struct.pack("<i", rem))
            self.buf.extend(b"\x00" * (rem - 4))

    def alloc(self, payload: bytes) -> int:
        total = (4 + len(payload) + 7) & ~7
        assert total <= 4096 - 32, f"cell too large for 4KiB hbin: {total}"
        if (len(self.buf) - self.cur_hbin_start) + total > 4096:
            self._finish_hbin()
            self._new_hbin()
        off = len(self.buf)
        self.buf.extend(struct.pack("<i", -total))
        self.buf.extend(payload)
        if total > 4 + len(payload):
            self.buf.extend(b"\x00" * (total - 4 - len(payload)))
        return off

    def add_value(self, name: str, vtype: int, data: bytes) -> int:
        name_b = name.encode("ascii")
        if len(data) <= 4:
            dlen = len(data) | 0x80000000
            doff = struct.unpack("<I", data.ljust(4, b"\x00"))[0]
        else:
            dlen = len(data)
            doff = self.alloc(data)
        vk = struct.pack("<2sHIIIHH", b"vk", len(name_b), dlen, doff, vtype, 1, 0) + name_b
        return self.alloc(vk)

    def add_key(self, name: str, parent_off: int, values: list, subkeys: dict, is_root: bool = False) -> int:
        self.nk_count += 1
        name_b = name.encode("ascii")
        flags = 0x20 | (0x0C if is_root else 0x00)  # KEY_COMP_NAME (+ ROOT)
        max_sub = max((len(s) * 2 for s in subkeys.keys()), default=0)
        max_vname = max((len(vn) * 2 for vn, _, _ in values), default=0)
        max_vdata = max((len(vd) for _, _, vd in values), default=0)
        nk = bytearray(76)
        nk[0:2] = b"nk"
        struct.pack_into("<H", nk, 2, flags)
        struct.pack_into("<Q", nk, 4, 0x01DB000000000000)
        struct.pack_into("<I", nk, 16, parent_off)
        struct.pack_into("<I", nk, 20, len(subkeys))
        struct.pack_into("<I", nk, 28, 0xFFFFFFFF)
        struct.pack_into("<I", nk, 32, 0xFFFFFFFF)  # volatile subkeys
        struct.pack_into("<I", nk, 36, len(values))
        struct.pack_into("<I", nk, 40, 0xFFFFFFFF)
        struct.pack_into("<I", nk, 44, self.sk_off)
        struct.pack_into("<I", nk, 48, 0xFFFFFFFF)  # class
        struct.pack_into("<I", nk, 52, max_sub)
        struct.pack_into("<I", nk, 60, max_vname)
        struct.pack_into("<I", nk, 64, max_vdata)
        struct.pack_into("<H", nk, 72, len(name_b))
        nk.extend(name_b)
        my_off = self.alloc(bytes(nk))

        if is_root:
            sk = struct.pack("<2sHIIII", b"sk", 0, 0, 0, 0, len(BCD_SD)) + BCD_SD
            self.sk_off = self.alloc(sk)
            struct.pack_into("<II", self.buf, self.sk_off + 8, self.sk_off, self.sk_off)
            struct.pack_into("<I", self.buf, my_off + 4 + 44, self.sk_off)

        if values:
            voffs = [self.add_value(vn, vt, vd) for vn, vt, vd in values]
            val_off = self.alloc(b"".join(struct.pack("<I", o) for o in voffs))
            struct.pack_into("<I", self.buf, my_off + 4 + 40, val_off)

        if subkeys:
            sub_items = []
            for sname in sorted(subkeys.keys(), key=lambda s: s.lower()):
                svals, ssubs = subkeys[sname]
                coff = self.add_key(sname, my_off, svals, ssubs, is_root=False)
                sub_items.append((sname, coff))
            lf = bytearray(struct.pack("<2sH", b"lf", len(sub_items)))
            for sname, coff in sub_items:
                hint = sname.encode("ascii")[:4].ljust(4, b"\x00")
                lf.extend(struct.pack("<I4s", coff, hint))
            sub_off = self.alloc(bytes(lf))
            struct.pack_into("<I", self.buf, my_off + 4 + 28, sub_off)

        return my_off

    def build(self, root_name: str, tree: tuple) -> bytes:
        rvals, rsubs = tree
        root_off = self.add_key(root_name, 0xFFFFFFFF, rvals, rsubs, is_root=True)
        struct.pack_into("<I", self.buf, self.sk_off + 16, self.nk_count)
        self._finish_hbin()
        hbin_sz = len(self.buf)

        hdr = bytearray(4096)
        hdr[0:4] = b"regf"
        struct.pack_into("<II", hdr, 4, 1, 1)              # seq1, seq2
        struct.pack_into("<Q", hdr, 12, 0x01DB000000000000) # timestamp
        struct.pack_into("<IIII", hdr, 20, 1, 3, 0, 1)     # v1.3, primary, direct
        struct.pack_into("<III", hdr, 36, root_off, hbin_sz, 1)
        fn = "BCD".encode("utf-16le")
        hdr[48 : 48 + len(fn)] = fn
        ck = 0
        for i in range(0, 508, 4):
            ck ^= struct.unpack_from("<I", hdr, i)[0]
        struct.pack_into("<I", hdr, 508, ck)
        return bytes(hdr) + bytes(self.buf)


def build_uefi_bcd() -> bytes:
    def reg_sz(s: str) -> bytes:
        return (s + "\x00").encode("utf-16le")

    def reg_multi_sz(items: list) -> bytes:
        return ("\x00".join(items) + "\x00\x00").encode("utf-16le")

    def elem(vtype: int, data: bytes):
        return ([("Element", vtype, data)], {})

    def obj(obj_type: int, elements: dict):
        return ([], {
            "Description": ([("Type", 4, struct.pack("<I", obj_type))], {}),
            "Elements": ([], elements),
        })

    bootmgr_elems = {
        "11000001": elem(3, make_gpt_device(SENTINEL_DISK, SENTINEL_ESP)),
        "12000002": elem(1, reg_sz(r"\EFI\Microsoft\Boot\bootmgfw.efi")),
        "12000004": elem(1, reg_sz("Windows Boot Manager")),
        "12000005": elem(1, reg_sz("zh-CN")),
        "23000003": elem(1, reg_sz(OSLOADER_GUID)),
        "24000001": elem(7, reg_multi_sz([OSLOADER_GUID])),
        "25000004": elem(3, struct.pack("<Q", 0)),  # timeout = 0
    }
    osloader_elems = {
        "11000001": elem(3, make_gpt_device(SENTINEL_DISK, SENTINEL_WIN)),
        "12000002": elem(1, reg_sz(r"\Windows\system32\winload.efi")),
        "12000004": elem(1, reg_sz("Windows 11")),
        "12000005": elem(1, reg_sz("zh-CN")),
        "16000048": elem(3, b"\x01"),  # nointegritychecks = on
        "16000049": elem(3, b"\x01"),  # testsigning = on
        "21000001": elem(3, make_gpt_device(SENTINEL_DISK, SENTINEL_WIN)),
        "22000002": elem(1, reg_sz(r"\Windows")),
        "25000020": elem(3, struct.pack("<Q", 0)),  # nx = OptIn
        "250000c2": elem(3, struct.pack("<Q", 1)),  # bootmenupolicy = Standard
        "250000e0": elem(3, struct.pack("<Q", 1)),  # bootstatuspolicy = IgnoreAllFailures
    }
    tree = ([], {
        "Description": ([
            ("KeyName", 1, reg_sz("BCD00000001")),
            ("System", 4, struct.pack("<I", 1)),
        ], {}),
        "Objects": ([], {
            BOOTMGR_GUID: obj(0x10100002, bootmgr_elems),
            OSLOADER_GUID: obj(0x10200003, osloader_elems),
        }),
    })
    return HiveBuilder().build("BCD00000000", tree)


def patch_system_hive_inplace(hive_path: str):
    """Patch inline REG_DWORD values in SYSTEM hive without altering hive layout."""
    data = bytearray(open(hive_path, "rb").read())
    assert data[:4] == b"regf", "SYSTEM is not a regf hive"
    root_off = struct.unpack_from("<I", data, 36)[0]
    base = 4096

    def find_child(nk_off: int, target: str):
        nsub = struct.unpack_from("<I", data, base + nk_off + 24)[0]
        sub_off = struct.unpack_from("<I", data, base + nk_off + 32)[0]
        if not nsub or sub_off == 0xFFFFFFFF:
            return None

        def iter_subs(off: int):
            sig = bytes(data[base + off + 4 : base + off + 6])
            cnt = struct.unpack_from("<H", data, base + off + 6)[0]
            if sig in (b"lf", b"lh"):
                for i in range(cnt):
                    yield struct.unpack_from("<I", data, base + off + 8 + i * 8)[0]
            elif sig == b"li":
                for i in range(cnt):
                    yield struct.unpack_from("<I", data, base + off + 8 + i * 4)[0]
            elif sig == b"ri":
                for i in range(cnt):
                    yield from iter_subs(struct.unpack_from("<I", data, base + off + 8 + i * 4)[0])

        tlow = target.lower()
        for coff in iter_subs(sub_off):
            nlen = struct.unpack_from("<H", data, base + coff + 76)[0]
            flags = struct.unpack_from("<H", data, base + coff + 6)[0]
            raw_nm = bytes(data[base + coff + 80 : base + coff + 80 + nlen])
            nm = raw_nm.decode("ascii" if (flags & 0x20) else "utf-16le", "replace")
            if nm.lower() == tlow:
                return coff
        return None

    def set_dword(key_path: str, val_name: str, new_val: int):
        cur = root_off
        for part in key_path.split("/"):
            cur = find_child(cur, part)
            if cur is None:
                raise RuntimeError(f"SYSTEM key not found: {key_path}")
        nval = struct.unpack_from("<I", data, base + cur + 40)[0]
        val_off = struct.unpack_from("<I", data, base + cur + 44)[0]
        assert nval and val_off != 0xFFFFFFFF, f"No values in {key_path}"
        for i in range(nval):
            voff = struct.unpack_from("<I", data, base + val_off + 4 + i * 4)[0]
            vnlen = struct.unpack_from("<H", data, base + voff + 6)[0]
            dlen = struct.unpack_from("<I", data, base + voff + 8)[0]
            vtype = struct.unpack_from("<I", data, base + voff + 16)[0]
            vflags = struct.unpack_from("<H", data, base + voff + 20)[0]
            raw_vn = bytes(data[base + voff + 24 : base + voff + 24 + vnlen])
            vn = raw_vn.decode("ascii" if (vflags & 1) else "utf-16le", "replace")
            if vn.lower() == val_name.lower():
                assert vtype == 4 and (dlen & 0x80000000), f"{key_path}/{val_name} not inline DWORD"
                old_val = struct.unpack_from("<I", data, base + voff + 12)[0]
                struct.pack_into("<I", data, base + voff + 12, new_val)
                print(f"  SYSTEM patch: {key_path}\\{val_name}: {old_val} -> {new_val}")
                return
        raise RuntimeError(f"SYSTEM value not found: {key_path}\\{val_name}")

    set_dword("ControlSet001/Services/partmgr/Parameters", "SanPolicy", 4)
    set_dword("ControlSet001/Services/wuauserv", "Start", 4)
    set_dword("ControlSet001/Services/UsoSvc", "Start", 4)
    set_dword("ControlSet001/Services/WaaSMedicSvc", "Start", 4)
    set_dword("ControlSet001/Control/CrashControl", "CrashDumpEnabled", 3)
    set_dword("ControlSet001/Control/CrashControl", "AutoReboot", 1)

    # Recompute regf header XOR checksum (first 508 bytes)
    ck = 0
    for i in range(0, 508, 4):
        ck ^= struct.unpack_from("<I", data, i)[0]
    struct.pack_into("<I", data, 508, ck)
    with open(hive_path, "wb") as f:
        f.write(data)


def build_esp(tmp_root: str):
    print("=== [1/2] Building tiny direct-boot super_esp.img ===", flush=True)
    sys.path.insert(0, os.path.join(PKG_DIR, "scripts"))
    import build_super_esp as bse

    stage = os.path.join(tmp_root, "esp_stage")
    wim_efi = os.path.join(tmp_root, "wim_efi")
    os.makedirs(os.path.join(stage, "EFI/Microsoft/Boot/zh-CN"), exist_ok=True)
    os.makedirs(os.path.join(stage, "EFI/Microsoft/Boot/Fonts"), exist_ok=True)
    os.makedirs(os.path.join(stage, "EFI/Boot"), exist_ok=True)
    os.makedirs(os.path.join(stage, "EFI/WOA"), exist_ok=True)
    os.makedirs(wim_efi, exist_ok=True)

    fonts = ("chs_boot.ttf", "msyh_boot.ttf", "segmono_boot.ttf", "segoe_slboot.ttf", "wgl4_boot.ttf")
    run([
        "wimlib-imagex", "extract", WIM_PATH, "1",
        "/Windows/Boot/EFI/bootmgfw.efi",
        "/Windows/Boot/EFI/boot.stl",
        "/Windows/Boot/EFI/zh-CN/bootmgfw.efi.mui",
        *[f"/Windows/Boot/Fonts/{font}" for font in fonts],
        f"--dest-dir={wim_efi}",
        "--no-acls", "--no-attributes",
    ])

    shutil.copyfile(os.path.join(wim_efi, "bootmgfw.efi"), os.path.join(stage, "EFI/Microsoft/Boot/bootmgfw.efi"))
    shutil.copyfile(os.path.join(wim_efi, "bootmgfw.efi"), os.path.join(stage, "EFI/Boot/bootaa64.efi"))
    shutil.copyfile(os.path.join(wim_efi, "boot.stl"), os.path.join(stage, "EFI/Microsoft/Boot/boot.stl"))
    shutil.copyfile(os.path.join(wim_efi, "bootmgfw.efi.mui"), os.path.join(stage, "EFI/Microsoft/Boot/zh-CN/bootmgfw.efi.mui"))
    for font in fonts:
        shutil.copyfile(os.path.join(wim_efi, font), os.path.join(stage, "EFI/Microsoft/Boot/Fonts", font))

    shutil.copyfile(
        os.path.join(PKG_DIR, "firmware/mu-p1-win11.bin"),
        os.path.join(stage, "EFI/WOA/mu-p1-win11.bin"),
    )

    bcd_bytes = build_uefi_bcd()
    with open(os.path.join(stage, "EFI/Microsoft/Boot/BCD"), "wb") as f:
        f.write(bcd_bytes)
    print(f"  Generated UEFI BCD hive ({len(bcd_bytes)} B) with woa_prep sentinels", flush=True)

    out_esp = os.path.join(OUT_DIR, "super_esp.img")
    bse.build_fat32_4kn_sparse(stage, out_esp, size_mib=272)


def build_userdata(tmp_root: str):
    print("=== [2/2] Building Stage-A win11_bootstrap_userdata.img ===", flush=True)
    raw_img = os.path.join(tmp_root, "win11_bootstrap.raw")
    run(["truncate", "-s", "28G", raw_img])
    run([
        "mkfs.ntfs", "-F", "-Q",
        "-s", "4096", "-c", "4096",
        "-H", "255", "-S", "63",
        "-p", str(USERDATA_START_LBA),
        "-L", "Win11",
        raw_img,
    ])

    print(f"==> Applying {WIM_PATH} directly into 4Kn NTFS image (28 GiB)...", flush=True)
    run(["wimlib-imagex", "apply", WIM_PATH, "1", raw_img])

    # Patch SYSTEM hive offline via ntfscat -> patch -> ntfscp
    sys_hive = os.path.join(tmp_root, "SYSTEM")
    with open(sys_hive, "wb") as f:
        subprocess.run(["ntfscat", "-f", raw_img, "/Windows/System32/config/SYSTEM"], stdout=f, check=True)
    patch_system_hive_inplace(sys_hive)
    run(["ntfscp", "-f", raw_img, sys_hive, "/Windows/System32/config/SYSTEM"])

    # Inject unattend.xml into existing dirs via ntfscp (wimlib apply refuses existing /Windows)
    unattend_tmp = os.path.join(tmp_root, "unattend.xml")
    write_utf8_bom_crlf(unattend_tmp, UNATTEND_XML)
    run(["ntfscp", "-f", raw_img, unattend_tmp, "/Windows/System32/Sysprep/unattend.xml"])
    run(["ntfscp", "-f", raw_img, unattend_tmp, "/Unattend.xml"])

    # Build TB710_DRIVERS-only overlay WIM (no /Windows collision) and apply into NTFS image
    ov_dir = os.path.join(tmp_root, "overlay")
    drv_dst = os.path.join(ov_dir, "TB710_DRIVERS")
    shutil.copytree(os.path.join(PKG_DIR, "drivers"), drv_dst)
    write_utf8_bom_crlf(os.path.join(drv_dst, "STAGE_A_BOOTSTRAP.ps1"), STAGE_A_BOOTSTRAP_PS1)
    write_utf8_bom_crlf(os.path.join(drv_dst, "SEAL_GOLDEN_IMAGE.ps1"), SEAL_GOLDEN_IMAGE_PS1)
    for fname, content in (("SetupComplete.cmd", SETUPCOMPLETE_CMD), ("SEAL_AND_SHUTDOWN.bat", SEAL_AND_SHUTDOWN_BAT)):
        norm = content.replace("\r\n", "\n").replace("\r", "\n").replace("\n", "\r\n")
        with open(os.path.join(drv_dst, fname), "wb") as f:
            f.write(norm.encode("ascii"))

    ov_wim = os.path.join(tmp_root, "overlay.wim")
    run(["wimlib-imagex", "capture", ov_dir, ov_wim, "tb710_overlay", "--compress=none"])
    run(["wimlib-imagex", "apply", ov_wim, "1", raw_img])

    out_sparse = os.path.join(OUT_DIR, "win11_bootstrap_userdata.img")
    print("==> Converting 28 GiB NTFS raw -> 4Kn Android sparse image...", flush=True)
    run(["img2simg", raw_img, out_sparse, "4096"])
    sz = os.path.getsize(out_sparse)
    digest = sha256_file(out_sparse)
    print(f"OK: {out_sparse} ({sz / (1024**3):.2f} GiB sparse, {sz} B)", flush=True)
    print(f"    sha256: {digest}", flush=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--esp-only", action="store_true")
    a = ap.parse_args()

    os.makedirs(OUT_DIR, exist_ok=True)
    td = tempfile.mkdtemp(prefix=".stage_a_", dir=OUT_DIR)
    try:
        build_esp(td)
        if not a.esp_only:
            build_userdata(td)
    finally:
        shutil.rmtree(td, ignore_errors=True)


if __name__ == "__main__":
    main()
