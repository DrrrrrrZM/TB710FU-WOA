@echo off
chcp 65001 >nul
title TB710FU WoA 充电触控断触修复 (tb710touch v1.0.0.4)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_touch.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
