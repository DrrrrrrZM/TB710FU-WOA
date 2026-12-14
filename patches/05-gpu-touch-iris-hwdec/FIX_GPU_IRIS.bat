@echo off
chcp 65001 >nul
title TB710FU WoA GPU / Touch / QcomIris HW Decode Patch (2026-12-13)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_gpu_iris.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
