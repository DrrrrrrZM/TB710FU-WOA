@echo off
setlocal enabledelayedexpansion

set "ESP=%~d0"
set "LOG=%ESP%\WIN11\install.log"
echo === TB710FU Windows 11 ARM64 Install Start === > "%LOG%"
echo ESP=%ESP% >> "%LOG%"
echo.
echo [1/6] Checking target partition (Disk 0 Partition 15: win11 ~192 GB)...
echo select disk 0 > X:\dp_check.txt
echo list partition >> X:\dp_check.txt
diskpart /s X:\dp_check.txt
diskpart /s X:\dp_check.txt >> "%LOG%"

echo.
echo [2/6] Formatting Disk 0 Partition 15 as 4Kn NTFS (W:\, label=Win11)...
echo select disk 0 > X:\dp_fmt.txt
echo select partition 15 >> X:\dp_fmt.txt
echo format fs=ntfs quick label=Win11 unit=4096 >> X:\dp_fmt.txt
echo assign letter=W >> X:\dp_fmt.txt
diskpart /s X:\dp_fmt.txt >> "%LOG%" 2>&1
if errorlevel 1 (
    echo ERROR: diskpart format/assign failed! Check %LOG%
    type "%LOG%"
    pause
    exit /b 1
)
dir W:\ >> "%LOG%" 2>&1

echo.
echo [3/6] Applying Windows 11 Pro ARM64 (26300.9457) to W:\ (takes ~1-2 min)...
dism /Apply-Image /ImageFile:%ESP%\WIN11\install.swm /SWMFile:%ESP%\WIN11\install*.swm /Index:1 /ApplyDir:W:\
if errorlevel 1 (
    echo ERROR: dism /Apply-Image failed!
    echo ERROR: dism failed >> "%LOG%"
    pause
    exit /b 1
)
echo DISM Apply-Image OK >> "%LOG%"

echo.
echo [4/6] Backing up WinPE BCD and generating Windows 11 UEFI BCD on %ESP%...
if not exist "%ESP%\EFI\Microsoft\Boot\BCD.bak-winpe" (
    copy /Y "%ESP%\EFI\Microsoft\Boot\BCD" "%ESP%\EFI\Microsoft\Boot\BCD.bak-winpe" >> "%LOG%" 2>&1
)
bcdboot W:\Windows /s %ESP% /f UEFI /l zh-CN >> "%LOG%" 2>&1
if errorlevel 1 (
    echo ERROR: bcdboot failed! Restoring WinPE BCD...
    copy /Y "%ESP%\EFI\Microsoft\Boot\BCD.bak-winpe" "%ESP%\EFI\Microsoft\Boot\BCD" >> "%LOG%" 2>&1
    type "%LOG%"
    pause
    exit /b 1
)
bcdedit /store "%ESP%\EFI\Microsoft\Boot\BCD" /set {default} testsigning on >> "%LOG%" 2>&1
bcdedit /store "%ESP%\EFI\Microsoft\Boot\BCD" /set {default} nointegritychecks on >> "%LOG%" 2>&1
bcdedit /store "%ESP%\EFI\Microsoft\Boot\BCD" /set {default} bootlog yes >> "%LOG%" 2>&1
bcdedit /store "%ESP%\EFI\Microsoft\Boot\BCD" /set {default} bootstatuspolicy IgnoreAllFailures >> "%LOG%" 2>&1
bcdedit /store "%ESP%\EFI\Microsoft\Boot\BCD" /enum all >> "%LOG%" 2>&1

echo.
echo [5/6] Applying offline registry hardening (SanPolicy=4, BypassNRO=1, WU disabled, Minidump)...
reg load HKLM\OFF_SYS W:\Windows\System32\config\SYSTEM >> "%LOG%" 2>&1
if errorlevel 1 (
    echo ERROR: reg load SYSTEM failed!
    pause
    exit /b 1
)
reg add HKLM\OFF_SYS\ControlSet001\Services\partmgr\Parameters /v SanPolicy /t REG_DWORD /d 4 /f >> "%LOG%" 2>&1
reg add HKLM\OFF_SYS\ControlSet001\Services\wuauserv /v Start /t REG_DWORD /d 4 /f >> "%LOG%" 2>&1
reg add HKLM\OFF_SYS\ControlSet001\Services\UsoSvc /v Start /t REG_DWORD /d 4 /f >> "%LOG%" 2>&1
reg add HKLM\OFF_SYS\ControlSet001\Services\WaaSMedicSvc /v Start /t REG_DWORD /d 4 /f >> "%LOG%" 2>&1
reg add HKLM\OFF_SYS\ControlSet001\Services\TrustedInstaller /v Start /t REG_DWORD /d 4 /f >> "%LOG%" 2>&1
reg add HKLM\OFF_SYS\ControlSet001\Control\CrashControl /v CrashDumpEnabled /t REG_DWORD /d 3 /f >> "%LOG%" 2>&1
reg add HKLM\OFF_SYS\ControlSet001\Control\CrashControl /v AutoReboot /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
reg unload HKLM\OFF_SYS >> "%LOG%" 2>&1

reg load HKLM\OFF_SW W:\Windows\System32\config\SOFTWARE >> "%LOG%" 2>&1
if errorlevel 1 (
    echo ERROR: reg load SOFTWARE failed!
    pause
    exit /b 1
)
reg add HKLM\OFF_SW\Microsoft\Windows\CurrentVersion\OOBE /v BypassNRO /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
reg add HKLM\OFF_SW\Policies\Microsoft\Windows\WindowsUpdate\AU /v NoAutoUpdate /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
reg add HKLM\OFF_SW\Policies\Microsoft\Windows\WindowsUpdate /v DoNotConnectToWindowsUpdateInternetLocations /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
reg unload HKLM\OFF_SW >> "%LOG%" 2>&1

echo.
echo [6/6] Staging debug helper scripts into W:\Win11Debug\...
mkdir W:\Win11Debug 2>nul
if exist "%ESP%\WIN11\Enable-OpenSSH.ps1" copy /Y "%ESP%\WIN11\Enable-OpenSSH.ps1" W:\Win11Debug\ >> "%LOG%" 2>&1

echo.
echo ====================================================================
echo  Windows 11 ARM64 installation + offline hardening COMPLETE!
echo  Log saved at: %LOG%
echo  Type: wpeutil reboot
echo  Then in U-Boot run dbg95 (fatload scsi 0:8) to boot Full Windows 11!
echo ====================================================================
echo === INSTALL COMPLETE === >> "%LOG%"
