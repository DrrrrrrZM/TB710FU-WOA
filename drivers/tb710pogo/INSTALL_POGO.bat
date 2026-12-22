@echo off
setlocal
title TB710FU Pogo root+VHF driver install
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_pogo.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" echo [FAILED] Exit code: %RC%
pause
exit /b %RC%
