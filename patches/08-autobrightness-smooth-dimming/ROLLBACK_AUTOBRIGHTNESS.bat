@echo off
chcp 65001 >nul
title TB710FU WoA 自动亮度与平滑调光修复回滚
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_autobrightness.ps1" -Rollback %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
