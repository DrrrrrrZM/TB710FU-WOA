@echo off
chcp 65001 >nul
title TB710FU WoA 屏幕刷新率修复及 144Hz 启用 (Adreno750 v1.0.16.2)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_refresh.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
