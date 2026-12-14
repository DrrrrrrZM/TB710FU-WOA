@echo off
chcp 65001 >nul
title TB710FU WoA Wi-Fi Fix (v1.0.0.3)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_wifi.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
