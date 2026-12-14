@echo off
set "DST=%PUBLIC%\win-ssh"
if not exist "%DST%" mkdir "%DST%"
echo Copying OpenSSH ARM64 setup files to %DST% ...
copy /y "%~dp0setup_openssh.ps1" "%DST%\" >nul
if errorlevel 1 (
    echo [ERROR] Failed to copy setup_openssh.ps1
    pause
    exit /b 1
)
if exist "%~dp0OpenSSH-ARM64.zip" (
    copy /y "%~dp0OpenSSH-ARM64.zip" "%DST%\" >nul
)
echo Launching elevated PowerShell installer ...
powershell -NoProfile -ExecutionPolicy Bypass -Command "Start-Process powershell -Verb RunAs -ArgumentList '-NoProfile','-ExecutionPolicy','Bypass','-NoExit','-File','%DST%\setup_openssh.ps1'"
