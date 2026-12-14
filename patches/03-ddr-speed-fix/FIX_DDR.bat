@echo off
chcp 65001 >nul
title TB710FU WoA 内存速率与动态调频修复补丁 (2026-12-12)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_ddr.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
