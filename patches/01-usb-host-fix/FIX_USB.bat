@echo off
chcp 65001 >nul
title TB710FU WoA USB Host Fix (tb710batt v1.0.0.15)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_usb.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
