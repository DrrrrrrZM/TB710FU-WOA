@echo off
chcp 65001 >nul
title TB710FU WoA Volume Keys Fix (tb710keys v1.0.0.7)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_keys.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
