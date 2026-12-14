@echo off
chcp 65001 >nul
title TB710FU WoA CPU/GPU 调度流畅度优化补丁回滚
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_boost.ps1" -Rollback %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
