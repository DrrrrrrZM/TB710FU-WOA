@echo off
chcp 65001 >nul
title TB710FU WoA Bluetooth Fix Rollback
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_bt.ps1" -Rollback %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
