@echo off
chcp 65001 >nul
title TB710FU WoA Bluetooth Boot Speed Fix (tb710bt v1.0.0.9)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_bt.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
