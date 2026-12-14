#!/usr/bin/env python3
"""Build TB710FU Direct-Fastboot Windows 11 ARM64 Release Package (NO WinPE, NO NBD).

Creates /run/media/asus/Work/PadProGT/out-woa/tb710fu-woa-direct-20261212/ with:
  - images/boot_a.img         (U-Boot + woa_prep: GPT fix, BCD GUID patch, A/B slot refresh)
  - images/misc_zero.img      (1 MiB zeroed BCB)
  - images/super_esp.img      (14 MiB sparse 4Kn FAT32: Mu dbg110 + BootMgr + v1.3 BCD)
  - images/win11_userdata.img (16 GiB sparse 4Kn NTFS: Win11 26300 + empty-password
                               Administrator auto-login + C: auto-extend + all 14 drivers
                               incl. EnableAdspApps=1 audio fix & certutil cert import)
  - tools/                    (fastboot.exe, AdbWinApi.dll, AdbWinUsbApi.dll)
  - flash.sh / flash.bat / check_env.bat / verify_files.bat / scripts/*.ps1
  - README.zh-CN.md / RELEASE_NOTES.md / checksums.txt
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = "/run/media/asus/Work/PadProGT"
PACK_DIR = os.path.join(ROOT, "work/woa-pack")
OLD_PKG = os.path.join(ROOT, "out-woa/tb710fu-woa-uefi-20261211")
BOOT_SRC = os.path.join(ROOT, "uefi-uboot/out/boot_uefi_uboot.img")
MISC_SRC = os.path.join(OLD_PKG, "images/misc_zero.img")
WIM_PATH = os.path.join(ROOT, "work/woa-win11-stage/install.wim")
OUT_ROOT = os.path.join(ROOT, "out-woa")
PKG_NAME = "tb710fu-woa-direct-20261212"
PKG_DIR = os.path.join(OUT_ROOT, PKG_NAME)
USERDATA_START_LBA = 5105064

sys.path.insert(0, PACK_DIR)
import build_direct_stage_a as stage_a  # noqa: E402

RELEASE_UNATTEND_XML = r"""<?xml version="1.0" encoding="utf-8"?>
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
          <Path>reg add HKLM\SOFTWARE\Microsoft\Windows\CurrentVersion\RunOnce /v TB710_Init /t REG_SZ /d "C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\TB710_DRIVERS\TB710_FIRSTBOOT.ps1" /f</Path>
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
          <CommandLine>C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\TB710_DRIVERS\TB710_FIRSTBOOT.ps1</CommandLine>
          <Description>Expand C:, install all 14 TB710FU drivers, and reboot cleanly</Description>
          <RequiresUserInput>false</RequiresUserInput>
        </SynchronousCommand>
      </FirstLogonCommands>
    </component>
  </settings>
</unattend>
"""

RELEASE_SETUPCOMPLETE_CMD = r"""@echo off
set "LOG=C:\Windows\TB710_SetupComplete.log"
echo === TB710FU SetupComplete Start %DATE% %TIME% === > "%LOG%"
if exist "C:\TB710_DRIVERS\TB710_FIRSTBOOT.ps1" (
    C:\Windows\System32\WindowsPowerShell\v1.0\powershell.exe -NoProfile -ExecutionPolicy Bypass -File "C:\TB710_DRIVERS\TB710_FIRSTBOOT.ps1" -FromSetupComplete >> "%LOG%" 2>&1
    echo TB710_FIRSTBOOT exit=%ERRORLEVEL% >> "%LOG%"
)
echo === TB710FU SetupComplete Done %DATE% %TIME% === >> "%LOG%"
exit /b 0
"""

RELEASE_FIRSTBOOT_PS1 = r"""#Requires -RunAsAdministrator
param([switch]$FromSetupComplete)
$ErrorActionPreference = 'Continue'
$Log = 'C:\Windows\TB710_FirstBoot.log'
$DoneFlag = 'C:\Windows\TB710_FirstBoot.done'
$DrvFlag = 'C:\Windows\TB710_DriversInstalled.flag'
$LockDir = 'C:\Windows\TB710_FirstBoot.lock'

function Log([string]$m) {
    $line = '[{0}] {1}' -f (Get-Date -Format 'HH:mm:ss'), $m
    Write-Host $line
    Add-Content -LiteralPath $Log -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue
}

if (Test-Path $DoneFlag) { exit 0 }

try {
    New-Item -ItemType Directory -Path $LockDir -ErrorAction Stop | Out-Null
} catch {
    Log "Another bootstrap instance is already running (FromSetupComplete=$FromSetupComplete), exiting."
    exit 0
}

try {
    if (-not $env:TEMP -or -not (Test-Path $env:TEMP)) { $env:TEMP = 'C:\Windows\Temp' }
    Log "=== TB710FU First-Boot Init Start (FromSetupComplete=$FromSetupComplete) ==="

    # 1. Permanent empty-password Administrator auto-logon
    cmd /c 'net user Administrator /active:yes' | Out-Null
    cmd /c 'net user Administrator ""' | Out-Null
    cmd /c 'net accounts /maxpwage:unlimited' | Out-Null
    $wl = 'HKLM:\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Winlogon'
    Set-ItemProperty -Path $wl -Name 'AutoAdminLogon' -Type String -Value '1'
    Set-ItemProperty -Path $wl -Name 'DefaultUserName' -Type String -Value 'Administrator'
    Set-ItemProperty -Path $wl -Name 'DefaultPassword' -Type String -Value ''
    Set-ItemProperty -Path $wl -Name 'DefaultDomainName' -Type String -Value ''
    Remove-ItemProperty -Path $wl -Name 'AutoLogonCount' -ErrorAction SilentlyContinue

    # 2. Expand C: NTFS filesystem to full userdata partition capacity (128G/256G/512G)
    Log 'Expanding C: NTFS filesystem to full partition capacity...'
    "select volume C`r`nextend filesystem`r`n" | Set-Content -Path 'C:\Windows\Temp\tb710_ext.dp' -Encoding Ascii
    $dpOut = diskpart /s 'C:\Windows\Temp\tb710_ext.dp' 2>&1 | Out-String
    Log ($dpOut.Trim())
    Remove-Item -LiteralPath 'C:\Windows\Temp\tb710_ext.dp' -Force -ErrorAction SilentlyContinue

    # 3. Disable unsupported S4 hibernate & fast startup
    powercfg /h off 2>&1 | Out-Null
    Set-ItemProperty -Path 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Power' -Name 'HiberbootEnabled' -Type DWord -Value 0 -ErrorAction SilentlyContinue

    # 4. Install all 14 TB710FU drivers (including EnableAdspApps=1 for audio)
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

    if ($FromSetupComplete) {
        Log 'SetupComplete phase finished cleanly; deferring reboot to RunOnce.'
    } elseif (Test-Path $DrvFlag) {
        # Remove test-signing private key (keep Root & TrustedPublisher public certs)
        Get-ChildItem Cert:\LocalMachine\My -ErrorAction SilentlyContinue | Where-Object { $_.Subject -eq 'CN=TB710FU-WOA-TestSign' } | Remove-Item -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath 'C:\Unattend.xml' -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath 'C:\Windows\System32\Sysprep\unattend.xml' -Force -ErrorAction SilentlyContinue
        Remove-Item -LiteralPath 'C:\Windows\Setup\Scripts\SetupComplete.cmd' -Force -ErrorAction SilentlyContinue
        Set-Content -Path $DoneFlag -Value (Get-Date -Format 'o') -Encoding Ascii
        Log 'First-boot init complete! Rebooting in 5 seconds so GPU/Wi-Fi/Audio/BT/Backlight/Sensors become active...'
        Start-Sleep -Seconds 5
        shutdown /r /t 0 /f
    } else {
        Log 'Drivers did not complete; NOT setting DoneFlag and skipping auto-reboot.'
    }
} finally {
    Remove-Item -LiteralPath $LockDir -Force -ErrorAction SilentlyContinue
}
"""

FLASH_SH = r'''#!/usr/bin/env bash
# TB710FU (小新 Pad Pro GT) Windows 11 ARM64 纯 Fastboot 直刷脚本（Linux 宿主机）
# 与 Windows 端 flash.bat / scripts/flash.ps1 执行完全一致的纯 Fastboot 分区写入序列。
# 用法: ./flash.sh [--skip-verify] [--yes]
# 警告: 会清空并重写 super 与 userdata 分区（清除原安卓系统及全部用户数据）！
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
FB="${FASTBOOT:-fastboot}"
IMG="$ROOT/images"

SKIP_VERIFY=0
ASSUME_YES=0

while [ $# -gt 0 ]; do
    case "$1" in
        --skip-verify) SKIP_VERIFY=1; shift ;;
        -y|--yes)      ASSUME_YES=1; shift ;;
        -h|--help)     sed -n '2,5p' "$0"; exit 0 ;;
        *)             echo "[错误] 未知参数: $1"; exit 1 ;;
    esac
done

mkdir -p "$ROOT/logs"
LOG_FILE="$ROOT/logs/flash-$(date +%Y%m%d-%H%M%S).log"
exec > >(tee -a "$LOG_FILE") 2>&1

say()  { printf '\n==> %s\n' "$*"; }
warn() { printf '[警告] %s\n' "$*"; }
fail() { printf '\n[错误] %s\n' "$*"; exit 1; }

to_bytes() {
    local v="${1:-}"
    if [[ "$v" =~ ^0[xX][0-9a-fA-F]+$ ]]; then printf '%d' "$((v))"
    elif [[ "$v" =~ ^[0-9]+$ ]]; then printf '%s' "$v"
    else printf '0'; fi
}

getvar() {
    local sel=()
    case "${1:-}" in ''|*\?*) ;; *) sel=(-s "$1") ;; esac
    "$FB" "${sel[@]}" getvar "$2" 2>&1 | sed -n "s/^${2}:[[:space:]]*//p" | tr -d '\r' | head -n1
}

echo "===================================================================="
echo "  TB710FU (小新 Pad Pro GT) Windows 11 ARM64 纯 Fastboot 直刷工具 (Linux)"
echo "  版本: 2026-12-12 (免 WinPE / 免 OOBE / 全量驱动 / 自动扩容)"
echo "  日志: $LOG_FILE"
echo "===================================================================="

command -v "$FB" >/dev/null 2>&1 || fail "找不到 fastboot，请安装 android-tools 或设置 FASTBOOT=/path/to/fastboot"

for f in misc_zero.img boot_a.img super_esp.img win11_userdata.img; do
    [ -f "$IMG/$f" ] || fail "缺少镜像文件: images/$f（请确保刷机包完整解压）"
done

say "1/4. 校验发行文件 SHA256"
if [ "$SKIP_VERIFY" -eq 0 ]; then
    ( cd "$ROOT" && sha256sum -c checksums.txt )
else
    warn "已按参数跳过 SHA256 校验（--skip-verify）"
fi

say "2/4. 检查 Fastboot 唯一设备与分区"
DEVS="$($FB devices | awk 'NF>=2 && $1!="no" {print $1}' | sort -u)"
N=$(printf '%s\n' "$DEVS" | grep -c . || true)
[ "$N" -eq 1 ] || fail "需要恰好 1 台 fastboot 设备，当前 $N 台：\n$DEVS"
SERIAL="$DEVS"
FBSEL=()
case "$SERIAL" in ''|*\?*) ;; *) FBSEL=(-s "$SERIAL") ;; esac

PRODUCT="$(getvar "$SERIAL" product)"
UNLOCKED="$(getvar "$SERIAL" unlocked)"
SLOT="$(getvar "$SERIAL" current-slot)"
SUPER_B="$(to_bytes "$(getvar "$SERIAL" partition-size:super)")"
UD_B="$(to_bytes "$(getvar "$SERIAL" partition-size:userdata)")"

echo "设备序列号 : $SERIAL"
echo "机型代号   : ${PRODUCT:-unknown}"
echo "BL 解锁状态: ${UNLOCKED:-unknown}"
echo "当前槽位   : ${SLOT:-unknown}"
echo "super      : $((SUPER_B / 1073741824)) GiB ($SUPER_B B)"
echo "userdata   : $((UD_B / 1073741824)) GiB ($UD_B B)"

if [ -n "$PRODUCT" ] && [[ ! "$PRODUCT" =~ TB710FU|tb710fu|sm8650|SM8650|topaz|pineapple|kalama ]]; then
    warn "检测到的机型代号为 '$PRODUCT'，请务必确认设备为联想小新 Pad Pro GT (TB710FU)！"
fi
if [ "$SUPER_B" -lt 10737418240 ]; then
    warn "super 读到 $SUPER_B B，当前不是可写的原厂 ABL Fastboot。"
    warn "请关机后长按【音量减 + 电源键】进入原厂 Fastboot 界面后重试。"
    fail "设备不具备可写入的 super 分区，已中止（未写入任何数据）。"
fi
[ "$UNLOCKED" = "yes" ] || fail "Bootloader 未解锁（unlocked=${UNLOCKED:-unknown}），已中止。"
if [ "$UD_B" -lt 30064771072 ]; then
    fail "userdata 分区小于 28 GiB（当前 $((UD_B / 1073741824)) GiB），无法直刷 Windows 镜像，请先恢复原厂分区表。"
fi

say "3/4. 刷机前最后确认"
cat <<'EOF'
即将执行纯 Fastboot 直刷（无需 WinPE，无需手动安装驱动）：
  [会写入]
    - boot_a   : 纯 Windows U-Boot（内置 woa_prep：自动修正 GPT/BCD GUID 并自动续满 A/B 槽计数）
    - misc     : 清零 BCB 启动标志
    - super    : 14 MiB 4Kn FAT32 ESP（Mu-Silicium dbg110 + Windows Boot Manager + UEFI BCD）
    - userdata : 预配置 Windows 11 ARM64 镜像（空密码 Administrator 自动登录 + 全量 14 项驱动 + 自动扩满 C 盘）
  [绝不触碰]
    - persist / modemst1 / modemst2 / fsg / fsc / devinfo / frp / keystore / ssd / LUN1-4 固件分区
EOF
if [ "$ASSUME_YES" -eq 0 ]; then
    read -r -p "确认清空数据并开始刷入？请输入大写 YES: " ans
    [ "$ans" = "YES" ] || { echo "已取消，设备未被修改。"; exit 0; }
fi

say "4/4. 开始通过 Fastboot 写入分区（请勿晃动或断开数据线）"
echo "[1/5] set_active a"
"$FB" "${FBSEL[@]}" set_active a || warn "set_active 返回非零，继续尝试写入。"
echo "[2/5] flash misc（清零 BCB）"
"$FB" "${FBSEL[@]}" flash misc "$IMG/misc_zero.img"
echo "[3/5] flash boot_a（纯 Windows U-Boot + woa_prep）"
"$FB" "${FBSEL[@]}" flash boot_a "$IMG/boot_a.img"
echo "[4/5] flash super（14 MiB 精简 ESP + Mu + BCD）"
"$FB" "${FBSEL[@]}" flash super "$IMG/super_esp.img"
echo "[5/5] flash userdata（Windows 11 ARM64 系统镜像，约 4~8 分钟）"
"$FB" "${FBSEL[@]}" flash userdata "$IMG/win11_userdata.img"

"$FB" "${FBSEL[@]}" reboot || warn "fastboot reboot 返回非零，若平板未自动重启请长按电源键重启。"

echo ""
echo "===================================================================="
echo "  纯 Fastboot 刷入全部完成！平板正在直接启动 Windows 11 ARM64。"
echo "  1. 首次开机自动跳过 OOBE，以 Administrator（空密码）直接进桌面；"
echo "  2. 首次启动会自动扩满 C 盘并安装全部 14 项驱动（含音频/触控/Wi-Fi/蓝牙/GPU/背光/传感器），"
echo "     安装完成后自动重启一次即可正常使用；"
echo "  3. 刷机日志已保存：$LOG_FILE"
echo "===================================================================="
'''

FLASH_BAT = r"""@echo off
chcp 65001 >nul
title TB710FU WoA Direct Fastboot Flasher (Windows 10/11)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\flash.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
"""

CHECK_ENV_BAT = r"""@echo off
chcp 65001 >nul
title TB710FU WoA Fastboot Environment Check
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\check_env.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
pause
exit /b %RC%
"""

VERIFY_FILES_BAT = r"""@echo off
chcp 65001 >nul
title TB710FU WoA Package SHA256 Verification
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\verify_files.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
pause
exit /b %RC%
"""

LIB_FASTBOOT_PS1 = r'''#Requires -Version 5.1
# lib-fastboot.ps1 - TB710FU WoA 纯 Fastboot 直刷公共函数 (Windows 10/11)

try { & "$env:SystemRoot\System32\chcp.com" 65001 | Out-Null } catch {}
[Console]::InputEncoding  = [System.Text.UTF8Encoding]::new($false)
[Console]::OutputEncoding = [System.Text.UTF8Encoding]::new($false)
$OutputEncoding           = [System.Text.UTF8Encoding]::new($false)

$script:PauseBeforeExit   = $false

function Say([string]$Text)  { Write-Host "`n== $Text" -ForegroundColor Cyan }
function Ok([string]$Text)   { Write-Host "   [OK] $Text" -ForegroundColor Green }
function Warn([string]$Text) { Write-Host "   [!!] $Text" -ForegroundColor Yellow }
function Fail([string]$Text) {
    Write-Host "`n[错误] $Text" -ForegroundColor Red
    try { Stop-Transcript | Out-Null } catch {}
    if ($script:PauseBeforeExit) {
        try { Read-Host '按回车键关闭窗口' | Out-Null } catch {}
    }
    exit 1
}

function Get-PackageRoot {
    Split-Path -Parent $PSScriptRoot
}

function Invoke-FastbootCapture {
    param([string]$Fastboot, [string[]]$Arguments)
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        $text = & $Fastboot @Arguments 2>&1 | Out-String
        return [pscustomobject]@{ Output = $text; Code = $LASTEXITCODE }
    } finally {
        $ErrorActionPreference = $prev
    }
}

function Invoke-FastbootLive {
    param([string]$Fastboot, [string[]]$Arguments)
    $prev = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    try {
        & $Fastboot @Arguments
        return $LASTEXITCODE
    } finally {
        $ErrorActionPreference = $prev
    }
}

function Get-FastbootExe {
    param([string]$Root)
    $bundled = Join-Path $Root 'tools\fastboot.exe'
    if (Test-Path -LiteralPath $bundled) { return $bundled }
    $cmd = Get-Command fastboot.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    Fail '未找到 tools\fastboot.exe，请确保已完整解压整个刷机包。'
}

function Test-PackageFiles {
    param([string]$Root)
    $required = @(
        'checksums.txt',
        'images\boot_a.img',
        'images\misc_zero.img',
        'images\super_esp.img',
        'images\win11_userdata.img',
        'tools\fastboot.exe',
        'tools\AdbWinApi.dll',
        'tools\AdbWinUsbApi.dll'
    )
    foreach ($rel in $required) {
        $p = Join-Path $Root $rel
        if (-not (Test-Path -LiteralPath $p)) {
            Fail "缺少文件：$rel —— 请将完整刷机包解压到本地磁盘后再运行。"
        }
    }
    Ok '刷机包必需文件齐全'
}

function Test-Checksums {
    param([string]$Root)
    $sums = Join-Path $Root 'checksums.txt'
    $bad = @()
    $lines = Get-Content -LiteralPath $sums -Encoding UTF8
    foreach ($line in $lines) {
        if ($line -notmatch '^\s*([0-9a-fA-F]{64})\s+\*?(.+?)\s*$') { continue }
        $want = $Matches[1].ToLowerInvariant()
        $rel  = $Matches[2] -replace '/', '\'
        $path = Join-Path $Root $rel
        if (-not (Test-Path -LiteralPath $path)) {
            $bad += "$rel (文件缺失)"
            continue
        }
        Write-Host "   校验 $rel ..." -NoNewline
        $got = (Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($got -ne $want) {
            Write-Host ' 失败' -ForegroundColor Red
            $bad += "$rel (预期 $want, 实际 $got)"
        } else {
            Write-Host ' 通过' -ForegroundColor Green
        }
    }
    if ($bad.Count -gt 0) {
        Fail ("SHA256 校验未通过：`n  " + ($bad -join "`n  "))
    }
    Ok '所有发行文件 SHA256 校验通过'
}

function Get-FastbootVar {
    param([string]$Fastboot, [string]$Serial, [string]$Name)
    $useSerial = $Serial -and ($Serial -notmatch '^\?+$')
    $argsList = if ($useSerial) { @('-s', $Serial, 'getvar', $Name) } else { @('getvar', $Name) }
    $r = Invoke-FastbootCapture $Fastboot $argsList
    if ($r.Output -match '(?i)FAILED|not found|unknown variable') { return '' }
    if ($r.Output -match "$([regex]::Escape($Name))`:\s*(\S+)") { return $Matches[1] }
    return ''
}

function Convert-HexOrDecToUInt64 {
    param([string]$Val)
    if ([string]::IsNullOrWhiteSpace($Val)) { return [uint64]0 }
    if ($Val -match '^0[xX]([0-9a-fA-F]+)$') { return [Convert]::ToUInt64($Matches[1], 16) }
    if ($Val -match '^\d+$') { return [uint64]$Val }
    return [uint64]0
}

function Get-DeviceInfo {
    param([string]$Fastboot)
    $dev = Invoke-FastbootCapture $Fastboot @('devices')
    $serials = @()
    foreach ($line in ($dev.Output -split "`r?`n")) {
        if ($line -match 'no permissions' -or $line -notmatch '^\s*(\S+)\s+\S') { continue }
        $serials += $Matches[1]
    }
    $online = ($serials.Count -eq 1)
    $serial = if ($online) { $serials[0] } else { '' }
    $info = [pscustomobject]@{
        Online       = $online
        DeviceCount  = $serials.Count
        AllSerials   = $serials
        Serial       = $serial
        Product      = ''
        Unlocked     = ''
        Slot         = ''
        SuperSize    = [uint64]0
        UserdataSize = [uint64]0
    }
    if (-not $online) { return $info }
    $info.Product      = Get-FastbootVar $Fastboot $serial 'product'
    $info.Unlocked     = Get-FastbootVar $Fastboot $serial 'unlocked'
    $info.Slot         = Get-FastbootVar $Fastboot $serial 'current-slot'
    $info.SuperSize    = Convert-HexOrDecToUInt64 (Get-FastbootVar $Fastboot $serial 'partition-size:super')
    $info.UserdataSize = Convert-HexOrDecToUInt64 (Get-FastbootVar $Fastboot $serial 'partition-size:userdata')
    return $info
}

function Assert-TabletReady {
    param([string]$Fastboot)
    $info = Get-DeviceInfo $Fastboot
    if ($info.DeviceCount -gt 1) {
        Fail "检测到 $($info.DeviceCount) 台 Fastboot 设备（$($info.AllSerials -join ', ')），请仅保留待刷机的 TB710FU 后重试。"
    }
    if (-not $info.Online) {
        Fail @'
未检测到处于 Fastboot 模式的设备。
请确认：
  1. 平板关机后长按【电源键 + 音量减键】进入原厂 ABL Fastboot 界面；
  2. 使用数据线直连电脑主板 USB 口；
  3. 若设备管理器有黄色感叹号，请安装 Google USB Driver。
'@
    }

    $spGiB = [math]::Round($info.SuperSize / 1GB, 2)
    $udGiB = [math]::Round($info.UserdataSize / 1GB, 1)
    Write-Host "   设备序列号 : $($info.Serial)"
    Write-Host "   机型代号   : $($info.Product)"
    Write-Host "   BL 解锁状态: $($info.Unlocked)"
    Write-Host "   当前槽位   : $($info.Slot)"
    Write-Host "   super      : ${spGiB} GiB"
    Write-Host "   userdata   : ${udGiB} GiB"

    if ($info.Product -and ($info.Product -notmatch 'TB710FU|tb710fu|sm8650|SM8650|topaz|pineapple|kalama')) {
        Warn "检测到的机型代号为 '$($info.Product)'，请确认设备确实为联想小新 Pad Pro GT (TB710FU)！"
    }
    if ($info.SuperSize -lt [uint64]10GB) {
        Warn "super 读到 ${spGiB} GiB，设备没有可用的分区信息。"
        Warn '请关机后长按【音量减 + 电源键】进入原厂 ABL Fastboot（不要使用 U-Boot 只读 Fastboot）。'
        Fail '设备不具备可写入的 super 分区，已中止（未写入任何数据）。'
    }
    if ($info.Unlocked -ne 'yes') {
        Fail "Bootloader 未解锁（unlocked=$($info.Unlocked)），请先解锁 BL。"
    }
    if ($info.UserdataSize -lt [uint64]28GB) {
        Fail "userdata 分区小于 28 GiB（当前 ${udGiB} GiB），无法直刷 Windows 镜像，请先恢复原厂分区表。"
    }
    Ok '设备状态与分区检查通过'
    return $info
}
'''

FLASH_PS1 = r'''#Requires -Version 5.1
<#
  flash.ps1 - 联想小新 Pad Pro GT (TB710FU) Windows 11 ARM64 纯 Fastboot 直刷脚本 (Windows 10/11)
  无需 WinPE、无需 Python、无需自备 ISO，双击 flash.bat 即可全自动刷入。
#>
[CmdletBinding()]
param(
    [switch]$SkipVerify,
    [switch]$Yes,
    [switch]$PauseOnExit
)

$ErrorActionPreference = 'Stop'
$ProgressPreference    = 'SilentlyContinue'

. "$PSScriptRoot\lib-fastboot.ps1"
$script:PauseBeforeExit = [bool]$PauseOnExit

$Root = Get-PackageRoot
if ($Root.StartsWith('\\')) {
    Fail '请勿在网络共享路径下运行，请将刷机包完整复制到本地磁盘后再运行。'
}

$LogDir = Join-Path $Root 'logs'
if (-not (Test-Path -LiteralPath $LogDir)) {
    New-Item -ItemType Directory -Path $LogDir -Force | Out-Null
}
$LogFile = Join-Path $LogDir ("flash-{0}.log" -f (Get-Date -Format 'yyyyMMdd-HHmmss'))
$TranscriptStarted = $false
try {
    Start-Transcript -Path $LogFile -Force | Out-Null
    $TranscriptStarted = $true
} catch {
    Warn "无法启动日志文件记录：$($_.Exception.Message)"
}

try {
    Write-Host '====================================================================' -ForegroundColor White
    Write-Host '  TB710FU (小新 Pad Pro GT) Windows 11 ARM64 纯 Fastboot 直刷工具' -ForegroundColor White
    Write-Host '  版本: 2026-12-12 (免 WinPE / 免 OOBE / 全量驱动 / 自动扩容)' -ForegroundColor Gray
    Write-Host "  日志: $LogFile" -ForegroundColor Gray
    Write-Host '====================================================================' -ForegroundColor White

    Say '步骤 1/4：检查刷机包完整性'
    Test-PackageFiles $Root
    if (-not $SkipVerify) {
        Test-Checksums $Root
    } else {
        Warn '已按参数跳过 SHA256 校验（-SkipVerify）'
    }

    Say '步骤 2/4：检测 Fastboot 唯一设备与分区'
    $Fastboot = Get-FastbootExe $Root
    $info = Assert-TabletReady $Fastboot
    $Serial = $info.Serial
    $sel = @()
    if ($Serial -and ($Serial -notmatch '^\?+$')) { $sel = @('-s', $Serial) }

    Say '步骤 3/4：刷机前最后确认'
    Write-Host @'
即将执行纯 Fastboot 直刷（无需 WinPE、无需手动装驱动），影响范围如下：
  [会写入]
    - boot_a   : 纯 Windows U-Boot（内置 woa_prep：自动修正 GPT/BCD GUID 并自动续满 A/B 槽计数）
    - misc     : 清零 BCB 启动标志
    - super    : 14 MiB 4Kn FAT32 ESP（Mu-Silicium dbg110 + Windows Boot Manager + UEFI BCD）
    - userdata : 预配置 Windows 11 ARM64 系统镜像（清空原用户数据！）
  [绝不触碰]
    - persist / modemst1 / modemst2 / fsg / fsc / devinfo / frp / keystore / ssd
    - boot_b / vbmeta* / dtbo* / vendor_boot* / init_boot* / LUN1-4 全部固件分区

重要提示：
  - 请确保底包为 ZUXOS 1.5.04.495，电量 >= 50%，使用主板直连 USB 口，刷写期间切勿晃动数据线！
  - 首次启动自动跳过 OOBE，以 Administrator（空密码）直进桌面，自动扩满 C 盘并安装全部 14 项驱动后重启一次。
'@ -ForegroundColor Yellow

    if (-not $Yes) {
        $ans = Read-Host '确认了解以上风险并开始刷入？请输入大写的 YES 后回车'
        if ($ans -cne 'YES') {
            Write-Host "`n已取消操作，设备未被修改。" -ForegroundColor Gray
            if ($TranscriptStarted) { try { Stop-Transcript | Out-Null } catch {} }
            if ($script:PauseBeforeExit) { try { Read-Host '按回车键关闭窗口' | Out-Null } catch {} }
            exit 0
        }
    }

    $miscImg  = Join-Path $Root 'images\misc_zero.img'
    $bootImg  = Join-Path $Root 'images\boot_a.img'
    $superImg = Join-Path $Root 'images\super_esp.img'
    $winImg   = Join-Path $Root 'images\win11_userdata.img'

    Say '步骤 4/4：开始通过 Fastboot 写入分区（请勿断开数据线）'

    Write-Host "`n[1/5] 切换活动槽位到 A (set_active a)..." -ForegroundColor Cyan
    $rc = Invoke-FastbootLive $Fastboot ($sel + @('set_active', 'a'))
    if ($rc -ne 0) { Warn "fastboot set_active a 未成功，继续尝试写入。" }

    Write-Host "`n[2/5] 清空 misc BCB 启动标志 (flash misc)..." -ForegroundColor Cyan
    $rc = Invoke-FastbootLive $Fastboot ($sel + @('flash', 'misc', $miscImg))
    if ($rc -ne 0) { Fail "fastboot flash misc 失败（退出码 $rc）" }

    Write-Host "`n[3/5] 刷入 boot_a 纯 Windows U-Boot (flash boot_a)..." -ForegroundColor Cyan
    $rc = Invoke-FastbootLive $Fastboot ($sel + @('flash', 'boot_a', $bootImg))
    if ($rc -ne 0) { Fail "fastboot flash boot_a 失败（退出码 $rc）" }

    Write-Host "`n[4/5] 刷入 super 精简 ESP (flash super，约 1 秒)..." -ForegroundColor Cyan
    $rc = Invoke-FastbootLive $Fastboot ($sel + @('flash', 'super', $superImg))
    if ($rc -ne 0) { Fail "fastboot flash super 失败（退出码 $rc）" }

    Write-Host "`n[5/5] 刷入 userdata Windows 11 ARM64 系统镜像 (flash userdata，约 4~8 分钟)..." -ForegroundColor Cyan
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    $rc = Invoke-FastbootLive $Fastboot ($sel + @('flash', 'userdata', $winImg))
    $sw.Stop()
    if ($rc -ne 0) { Fail "fastboot flash userdata 失败（退出码 $rc）。请保持在 Fastboot 界面，换线/换主板 USB 口后重试。" }
    Ok ("userdata 刷入完成，耗时 {0:mm\:ss}" -f $sw.Elapsed)

    Write-Host "`n正在重启进入 Windows 11 ARM64..." -ForegroundColor Cyan
    $rc = Invoke-FastbootLive $Fastboot ($sel + @('reboot'))
    if ($rc -ne 0) { Warn "fastboot reboot 返回退出码 $rc，若平板未自动重启请长按电源键重启。" }

    Write-Host "`n====================================================================" -ForegroundColor Green
    Write-Host '  纯 Fastboot 刷入全部完成！平板正在直接启动 Windows 11 ARM64。' -ForegroundColor Green
    Write-Host '  1. 首次开机自动跳过 OOBE，以 Administrator（空密码）直接进入桌面；' -ForegroundColor White
    Write-Host '  2. 首次启动会自动扩满 C 盘并安装全部 14 项驱动（含音频/触控/Wi-Fi/蓝牙/GPU/背光/传感器），' -ForegroundColor White
    Write-Host '     安装完成后自动重启一次即可正常使用；' -ForegroundColor White
    Write-Host "  3. 本次刷机日志已保存：$LogFile" -ForegroundColor Gray
    Write-Host '====================================================================' -ForegroundColor Green
} catch {
    Write-Host "`n[错误] 刷机过程中出现未预期异常：$($_.Exception.Message)" -ForegroundColor Red
    if ($TranscriptStarted) { try { Stop-Transcript | Out-Null } catch {} }
    if ($script:PauseBeforeExit) { try { Read-Host '按回车键关闭窗口' | Out-Null } catch {} }
    exit 1
} finally {
    if ($TranscriptStarted) {
        try { Stop-Transcript | Out-Null } catch {}
    }
}
if ($script:PauseBeforeExit) {
    try { Read-Host '按回车键关闭窗口' | Out-Null } catch {}
}
'''

CHECK_ENV_PS1 = r'''#Requires -Version 5.1
# check_env.ps1 - 检查 TB710FU WoA 纯 Fastboot 直刷环境

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\lib-fastboot.ps1"

$Root = Get-PackageRoot
Say '检查刷机包完整文件'
Test-PackageFiles $Root

Say '检测 Fastboot 设备与分区'
$Fastboot = Get-FastbootExe $Root
$null = Assert-TabletReady $Fastboot
Ok '环境检测全部通过，可以直接双击 flash.bat 开始纯 Fastboot 刷入。'
'''

VERIFY_FILES_PS1 = r'''#Requires -Version 5.1
# verify_files.ps1 - 校验 TB710FU WoA 刷机包全部发行文件 SHA256

$ErrorActionPreference = 'Stop'
. "$PSScriptRoot\lib-fastboot.ps1"

$Root = Get-PackageRoot
Say '校验 TB710FU WoA 刷机包完整性'
Test-PackageFiles $Root
Test-Checksums $Root
'''

README_MD = r"""# 联想小新 Pad Pro GT (TB710FU) Windows 11 ARM64 纯 Fastboot 直刷包

本刷机包为 **纯 Fastboot 直刷版（2026-12-12）**：Linux 与 Windows 刷机流程完全一致，**无需 WinPE、无需 NBD、无需手动配置 BCD、无需手动安装驱动**。刷完重启即可跳过 OOBE，以 `Administrator`（空密码）直接进入桌面，并自动按设备实际容量（128G / 256G / 512G）扩满 C 盘。

## 一、刷前准备

1. **机型与底包**：联想小新 Pad Pro GT（TB710FU / SM8650），Bootloader 已解锁，底包建议为 **ZUXOS 1.5.04.495**。
2. **已验证配置**：`12+256` 已实机验证；`8+128 / 8+256 / 12+512` 动态内存探测与 C 盘自动扩容已支持（实验性，刷前请备份数据）。
3. **电量与数据线**：平板电量建议 >= 50%，数据线直连电脑主板 USB 口（避免使用集线器/延长线）。
4. **清空提示**：刷入会清空原安卓系统及 `userdata` 全部数据；绝不触碰 `persist / modemst1 / modemst2 / fsg / fsc / devinfo / frp / keystore / ssd` 及 LUN1-4 固件分区。

## 二、刷机步骤（Windows / Linux 完全一致）

### 1. 进入原厂 ABL Fastboot
- 平板完全关机，长按 **音量减 + 电源键** 进入原厂 Fastboot 界面，用数据线连接电脑。
- Windows 若设备管理器出现黄色感叹号，请先安装 Google USB Driver。

### 2. 一键刷入
- **Windows 10/11**：将压缩包完整解压到本地磁盘后，双击 **`flash.bat`**（可选先双击 `check_env.bat` 检查设备），按提示输入大写 `YES` 回车即可。
- **Linux**：在解压目录终端执行：
  ```bash
  ./flash.sh
  ```

两边执行的纯 Fastboot 命令序列完全一致：
```text
fastboot set_active a
fastboot flash misc     images/misc_zero.img
fastboot flash boot_a   images/boot_a.img
fastboot flash super    images/super_esp.img
fastboot flash userdata images/win11_userdata.img
fastboot reboot
```

> `userdata` 镜像为 16 GiB 稀疏镜像，刷写耗时约 4~8 分钟，期间切勿晃动或断开数据线。若中途 USB 掉线，长按电源键 15 秒强制断电后重新进入 Fastboot 再次运行脚本即可（幂等）。

## 三、首次启动说明

1. U-Boot 内置的 `woa_prep` 会在启动 Mu-Silicium UEFI 前自动完成：
   - 修正 `super` 分区类型为 ESP、`userdata` 分区类型为 Basic Data；
   - 将当前平板的真实 Disk/ESP/Userdata GUID 自动写入 `EFI\Microsoft\Boot\BCD`；
   - 每次启动自动刷新高通 A/B 槽成功标志与重试计数，防止多次重启后掉回 Bootloader。
2. Windows 11 首次启动自动跳过 OOBE，以 **`Administrator`（空密码）** 自动登录桌面，自动执行 `diskpart extend filesystem` 扩满 C 盘，并自动安装全部 14 项 TB710FU 驱动（含音频 `EnableAdspApps=1`、触控、Wi-Fi 7、蓝牙、Adreno 750 GPU、双 SY7758 背光、EPSS 调频、传感器/自动旋转/ALS 自动亮度、三摄、按键、霍尔合盖、离线人脸识别框架），完成后自动重启一次即可正常使用。
3. 驱动使用测试签名（`CN=TB710FU-WOA-TestSign`），BCD 已默认开启 `testsigning` 与 `nointegritychecks`；系统已禁用 Windows Update 自动更新以防破坏 WoA 引导。
"""

RELEASE_NOTES_MD = r"""# Release Notes — TB710FU WoA Direct Fastboot (2026-12-12)

## 核心变更

1. **彻底移除 WinPE 与 NBD，改为纯 Fastboot 直刷**：
   - Linux (`flash.sh`) 与 Windows (`flash.bat` / `scripts/flash.ps1`) 执行完全一致的 5 步纯 Fastboot 写入流程。
   - `super_esp.img` 精简至 14 MiB 4Kn FAT32 稀疏镜像（仅含 Mu-Silicium `dbg110` + Windows Boot Manager + 标准 v1.3 UEFI BCD）。
2. **U-Boot `woa_prep` 自动引导修复**：
   - 启动前自动幂等修正 `super`(ESP) / `userdata`(Basic Data) / `proinfo` 分区类型，并自动向 BCD 回填当前平板真实 GUID。
   - 新增 `mark_ab_slot_successful()`：每次开机自动刷新 LUN4 (`sde`) 活动 `*_a` 分区 byte 54（`successful=1, tries=3, unbootable=0`），彻底解决 Windows 下多次重启后掉回 Bootloader 的问题。
3. **免 OOBE 空密码 `Administrator` 直进桌面 + 自动扩容 + 全量 14 项驱动**：
   - 首次开机自动执行 `diskpart extend filesystem` 动态适配 128G / 256G / 512G 容量。
   - 修复 `INSTALL_ALL_DRIVERS.ps1`：`tb710sensors\fs` 同路径自拷贝跳过、证书导入改用 `.NET` + `certutil -addstore`（解决 `0x80070005` 拒绝访问）、写入 `tb710batt\Parameters\EnableAdspApps = 1`（解决系统无声）。
4. **Windows 解压与编码兼容**：
   - 所有 `.ps1` / `.md` 统一 UTF-8 with BOM + CRLF，`.bat` 纯 ASCII + CRLF，`.sh` 无 BOM + LF。
   - 7z 归档使用 `-m0=LZMA2:d=16m -mf=off -mx=5`（禁用 ARM64 过滤器与超大字典），兼容 Windows 各类解压工具。

## 已知限制
- 驱动采用测试签名（`CN=TB710FU-WOA-TestSign`），需保持 `testsigning on`。
- 首次进入桌面完成驱动安装后会自动重启一次，重启后全部硬件与音频通道完全生效。
"""


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_bom_crlf(path: str, text: str):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    norm = text.replace("\r\n", "\n").replace("\r", "\n").replace("\n", "\r\n")
    with open(path, "wb") as f:
        f.write(b"\xef\xbb\xbf" + norm.encode("utf-8"))


def write_ascii_crlf(path: str, text: str):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    norm = text.replace("\r\n", "\n").replace("\r", "\n").replace("\n", "\r\n")
    with open(path, "wb") as f:
        f.write(norm.encode("ascii"))


def write_nobom_lf(path: str, text: str):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    norm = text.replace("\r\n", "\n").replace("\r", "\n")
    with open(path, "wb") as f:
        f.write(norm.encode("utf-8"))


def verify_sparse(path: str):
    with open(path, "rb") as f:
        magic, maj, mnr, fhs, chs, blk, tb, tc, cs = struct.unpack("<IHHHHIIII", f.read(28))
        f.seek(fhs)
        cum = 0
        for _ in range(tc):
            t, r, cz, tsz = struct.unpack("<HHII", f.read(chs))
            cum += cz
            f.seek(tsz - chs, 1)
        pos = f.tell()
    sz = os.path.getsize(path)
    assert magic == 0xED26FF3A and blk == 4096 and cum == tb and pos == sz, f"Invalid sparse image: {path}"
    print(f"  [OK] sparse {os.path.basename(path)}: {sz / (1024**3):.2f} GiB ({sz} B), raw={tb * blk / (1024**3):.2f} GiB, chunks={tc}", flush=True)


def build_release_userdata(tmp_root: str, out_sparse: str):
    print("=== [2/5] Building release win11_userdata.img (28 GiB 4Kn NTFS -> sparse) ===", flush=True)
    raw_img = os.path.join(tmp_root, "win11_release.raw")
    stage_a.run(["truncate", "-s", "28G", raw_img])
    stage_a.run([
        "mkfs.ntfs", "-F", "-Q",
        "-s", "4096", "-c", "4096",
        "-H", "255", "-S", "63",
        "-p", str(USERDATA_START_LBA),
        "-L", "Win11",
        raw_img,
    ])
    stage_a.run(["wimlib-imagex", "apply", WIM_PATH, "1", raw_img])

    sys_hive = os.path.join(tmp_root, "SYSTEM")
    with open(sys_hive, "wb") as f:
        subprocess.run(["ntfscat", "-f", raw_img, "/Windows/System32/config/SYSTEM"], stdout=f, check=True)
    stage_a.patch_system_hive_inplace(sys_hive)
    stage_a.run(["ntfscp", "-f", raw_img, sys_hive, "/Windows/System32/config/SYSTEM"])

    unattend_tmp = os.path.join(tmp_root, "unattend.xml")
    write_bom_crlf(unattend_tmp, RELEASE_UNATTEND_XML)
    stage_a.run(["ntfscp", "-f", raw_img, unattend_tmp, "/Windows/System32/Sysprep/unattend.xml"])
    stage_a.run(["ntfscp", "-f", raw_img, unattend_tmp, "/Unattend.xml"])

    ov_dir = os.path.join(tmp_root, "overlay")
    drv_dst = os.path.join(ov_dir, "TB710_DRIVERS")
    shutil.copytree(os.path.join(OLD_PKG, "drivers"), drv_dst)
    # Verify EnableAdspApps=1 and certutil fix are present in INSTALL_ALL_DRIVERS.ps1
    drv_ps1 = open(os.path.join(drv_dst, "INSTALL_ALL_DRIVERS.ps1"), "rb").read()
    assert b"EnableAdspApps" in drv_ps1 and b"certutil.exe -addstore" in drv_ps1, "INSTALL_ALL_DRIVERS.ps1 missing audio/cert fixes!"

    write_bom_crlf(os.path.join(drv_dst, "TB710_FIRSTBOOT.ps1"), RELEASE_FIRSTBOOT_PS1)
    write_ascii_crlf(os.path.join(drv_dst, "SetupComplete.cmd"), RELEASE_SETUPCOMPLETE_CMD)

    ov_wim = os.path.join(tmp_root, "overlay.wim")
    stage_a.run(["wimlib-imagex", "capture", ov_dir, ov_wim, "tb710_release_overlay", "--compress=none"])
    stage_a.run(["wimlib-imagex", "apply", ov_wim, "1", raw_img])

    os.makedirs(os.path.dirname(out_sparse), exist_ok=True)
    stage_a.run(["img2simg", raw_img, out_sparse, "4096"])
    verify_sparse(out_sparse)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--no-archive", action="store_true", help="Skip 7z archive creation")
    a = ap.parse_args()

    for p in (BOOT_SRC, MISC_SRC, WIM_PATH, os.path.join(OLD_PKG, "drivers/INSTALL_ALL_DRIVERS.ps1")):
        assert os.path.isfile(p), f"Missing required input: {p}"

    if os.path.exists(PKG_DIR):
        shutil.rmtree(PKG_DIR)
    os.makedirs(os.path.join(PKG_DIR, "images"), exist_ok=True)
    os.makedirs(os.path.join(PKG_DIR, "scripts"), exist_ok=True)
    os.makedirs(os.path.join(PKG_DIR, "tools"), exist_ok=True)

    print("=== [1/5] Copying boot_a.img, misc_zero.img, tools, and building super_esp.img ===", flush=True)
    shutil.copyfile(BOOT_SRC, os.path.join(PKG_DIR, "images/boot_a.img"))
    shutil.copyfile(MISC_SRC, os.path.join(PKG_DIR, "images/misc_zero.img"))
    for tool in ("fastboot.exe", "AdbWinApi.dll", "AdbWinUsbApi.dll"):
        shutil.copyfile(os.path.join(OLD_PKG, "tools", tool), os.path.join(PKG_DIR, "tools", tool))

    td = tempfile.mkdtemp(prefix=".rel_build_", dir=OUT_ROOT)
    try:
        stage_a.OUT_DIR = os.path.join(PKG_DIR, "images")
        stage_a.build_esp(td)
        verify_sparse(os.path.join(PKG_DIR, "images/super_esp.img"))
        build_release_userdata(td, os.path.join(PKG_DIR, "images/win11_userdata.img"))
    finally:
        shutil.rmtree(td, ignore_errors=True)

    print("=== [3/5] Writing Linux & Windows pure-fastboot scripts and docs ===", flush=True)
    write_nobom_lf(os.path.join(PKG_DIR, "flash.sh"), FLASH_SH)
    write_ascii_crlf(os.path.join(PKG_DIR, "flash.bat"), FLASH_BAT)
    write_ascii_crlf(os.path.join(PKG_DIR, "check_env.bat"), CHECK_ENV_BAT)
    write_ascii_crlf(os.path.join(PKG_DIR, "verify_files.bat"), VERIFY_FILES_BAT)
    write_bom_crlf(os.path.join(PKG_DIR, "scripts/lib-fastboot.ps1"), LIB_FASTBOOT_PS1)
    write_bom_crlf(os.path.join(PKG_DIR, "scripts/flash.ps1"), FLASH_PS1)
    write_bom_crlf(os.path.join(PKG_DIR, "scripts/check_env.ps1"), CHECK_ENV_PS1)
    write_bom_crlf(os.path.join(PKG_DIR, "scripts/verify_files.ps1"), VERIFY_FILES_PS1)
    write_bom_crlf(os.path.join(PKG_DIR, "README.zh-CN.md"), README_MD)
    write_bom_crlf(os.path.join(PKG_DIR, "RELEASE_NOTES.md"), RELEASE_NOTES_MD)

    # Normalize permissions (>= 0644 files, 0755 dirs & flash.sh)
    for dp, dns, fns in os.walk(PKG_DIR):
        os.chmod(dp, 0o755)
        for fn in fns:
            os.chmod(os.path.join(dp, fn), 0o644)
    os.chmod(os.path.join(PKG_DIR, "flash.sh"), 0o755)

    # Encoding gate
    for rel in ("scripts/lib-fastboot.ps1", "scripts/flash.ps1", "scripts/check_env.ps1", "scripts/verify_files.ps1", "README.zh-CN.md", "RELEASE_NOTES.md"):
        b = open(os.path.join(PKG_DIR, rel), "rb").read()
        assert b.startswith(b"\xef\xbb\xbf") and b.count(b"\n") == b.count(b"\r\n"), f"Bad BOM/CRLF: {rel}"
    for rel in ("flash.bat", "check_env.bat", "verify_files.bat"):
        b = open(os.path.join(PKG_DIR, rel), "rb").read()
        assert all(c < 128 for c in b) and b.count(b"\n") == b.count(b"\r\n"), f"Bad ASCII/CRLF: {rel}"
    b_sh = open(os.path.join(PKG_DIR, "flash.sh"), "rb").read()
    assert not b_sh.startswith(b"\xef\xbb\xbf") and b"\r" not in b_sh, "Bad flash.sh encoding"
    subprocess.run(["bash", "-n", os.path.join(PKG_DIR, "flash.sh")], check=True)
    print("  [OK] Encoding & syntax gate passed", flush=True)

    print("=== [4/5] Generating checksums.txt ===", flush=True)
    targets = [
        "images/boot_a.img",
        "images/misc_zero.img",
        "images/super_esp.img",
        "images/win11_userdata.img",
        "tools/fastboot.exe",
        "tools/AdbWinApi.dll",
        "tools/AdbWinUsbApi.dll",
        "scripts/lib-fastboot.ps1",
        "scripts/flash.ps1",
        "scripts/check_env.ps1",
        "scripts/verify_files.ps1",
        "flash.sh",
        "flash.bat",
        "check_env.bat",
        "verify_files.bat",
        "README.zh-CN.md",
        "RELEASE_NOTES.md",
    ]
    sums_path = os.path.join(PKG_DIR, "checksums.txt")
    with open(sums_path, "w", encoding="utf-8", newline="\n") as f:
        for rel in targets:
            d = sha256_file(os.path.join(PKG_DIR, rel))
            f.write(f"{d}  {rel}\n")
            print(f"  {d}  {rel}", flush=True)
    os.chmod(sums_path, 0o644)
    subprocess.run(["sha256sum", "-c", "checksums.txt"], cwd=PKG_DIR, check=True, stdout=subprocess.DEVNULL)
    print(f"  [OK] checksums.txt verified ({len(targets)} entries)", flush=True)

    if not a.no_archive:
        print("=== [5/5] Packing Windows-compatible .7z archive (LZMA2:16m, -mf=off, -mx=5) ===", flush=True)
        seven = os.path.join(OUT_ROOT, f"{PKG_NAME}.7z")
        for p in (seven, seven + ".sha256"):
            if os.path.exists(p):
                os.remove(p)
        stage_a.run([
            "7z", "a", "-t7z", "-m0=LZMA2:d=16m", "-mf=off", "-mx=5", "-mmt=on",
            seven, PKG_NAME, "-xr!logs",
        ], cwd=OUT_ROOT)
        d7 = sha256_file(seven)
        with open(seven + ".sha256", "w", encoding="utf-8", newline="\n") as f:
            f.write(f"{d7}  {os.path.basename(seven)}\n")
        print(f"OK: {seven} ({os.path.getsize(seven) / (1024**3):.2f} GiB, {os.path.getsize(seven)} B)", flush=True)
        print(f"    sha256: {d7}", flush=True)

    print("\nRELEASE_PACKAGE_DONE", flush=True)


if __name__ == "__main__":
    main()
