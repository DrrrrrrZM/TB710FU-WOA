@echo off
chcp 65001 >nul
title TB710FU WoA CPU/GPU 调度流畅度与触控提频深度优化补丁 (2026-12-13)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_boost.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
