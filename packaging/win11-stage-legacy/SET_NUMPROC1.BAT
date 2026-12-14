@echo off
setlocal
set "ESP=%~d0"
set "BCD=%ESP%\EFI\Microsoft\Boot\BCD"
set "LOG=%ESP%\WIN11\numproc1.log"

echo === TB710FU Win11 BCD: Set numproc 1 + SOS verbose boot === > "%LOG%"
echo ESP=%ESP% >> "%LOG%"

if not exist "%BCD%" (
    echo ERROR: %BCD% not found!
    pause
    exit /b 1
)

if not exist "%BCD%.bak-pre-numproc1" (
    copy /Y "%BCD%" "%BCD%.bak-pre-numproc1" >> "%LOG%" 2>&1
)

bcdedit /store "%BCD%" /set {default} numproc 1 >> "%LOG%" 2>&1
if errorlevel 1 echo [WARN] set numproc failed >> "%LOG%"
bcdedit /store "%BCD%" /set {default} sos on >> "%LOG%" 2>&1
bcdedit /store "%BCD%" /set {default} bootux disabled >> "%LOG%" 2>&1
bcdedit /store "%BCD%" /set {default} bootmenupolicy legacy >> "%LOG%" 2>&1
bcdedit /store "%BCD%" /set {default} bootlog yes >> "%LOG%" 2>&1
bcdedit /store "%BCD%" /set {default} bootstatuspolicy IgnoreAllFailures >> "%LOG%" 2>&1

echo.
echo === Current {default} entry ===
bcdedit /store "%BCD%" /enum {default}
bcdedit /store "%BCD%" /enum {default} >> "%LOG%" 2>&1
echo.
echo Done! Type: wpeutil reboot
echo Log saved to %LOG%
