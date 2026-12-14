@echo off
chcp 65001 >nul
title TB710FU WoA QcomIris HW Decode Check
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_gpu_iris.ps1" -VerifyOnly %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
