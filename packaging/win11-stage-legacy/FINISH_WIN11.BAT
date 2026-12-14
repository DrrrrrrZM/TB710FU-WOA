@echo off
setlocal enabledelayedexpansion

set "ESP=%~d0"
set "LOG=%ESP%\WIN11\finish.log"
echo === TB710FU Windows 11 ARM64 Finalize (bcdboot + hardening) === > "%LOG%"
echo ESP=%ESP% >> "%LOG%"

echo.
echo [1/4] Mounting Disk 0 Partition 15 (win11) as W:\ (no format)...
echo select disk 0 > X:\dp_w.txt
echo select partition 15 >> X:\dp_w.txt
echo remove noerr >> X:\dp_w.txt
echo assign letter=W >> X:\dp_w.txt
diskpart /s X:\dp_w.txt >> "%LOG%" 2>&1
if errorlevel 1 (
    echo ERROR: diskpart assign W: failed! Check %LOG%
    type "%LOG%"
    pause
    exit /b 1
)
if not exist "W:\Windows\System32\ntoskrnl.exe" (
    echo ERROR: W:\Windows\System32\ntoskrnl.exe not found! Aborting before touching BCD.
    dir W:\ >> "%LOG%" 2>&1
    type "%LOG%"
    pause
    exit /b 1
)
echo Verified W:\Windows\System32\ntoskrnl.exe present. >> "%LOG%"

echo.
echo [2/4] Backing up WinPE BCD and generating Windows 11 UEFI BCD on %ESP%...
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
echo [3/4] Applying offline registry hardening (SanPolicy=4, BypassNRO=1, WU disabled, Minidump)...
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
echo [4/4] Staging debug helper scripts into W:\Win11Debug\...
mkdir W:\Win11Debug 2>nul
if exist "%ESP%\WIN11\Enable-OpenSSH.ps1" copy /Y "%ESP%\WIN11\Enable-OpenSSH.ps1" W:\Win11Debug\ >> "%LOG%" 2>&1

echo.
echo ====================================================================
echo  Windows 11 ARM64 BCD + offline hardening COMPLETE!
echo  Log saved at: %LOG%
echo  Type: wpeutil reboot
echo  Then in U-Boot boot dbg96 to enter Full Windows 11!
echo ====================================================================
echo === FINISH COMPLETE === >> "%LOG%"
