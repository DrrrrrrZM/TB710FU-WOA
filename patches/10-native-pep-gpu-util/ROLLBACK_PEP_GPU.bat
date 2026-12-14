@echo off
chcp 65001 >nul
title TB710FU WoA 原生 CPU 调频 PEP / 插槽 / GPU 占用率修复回滚
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_pep_gpu.ps1" -Rollback %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
