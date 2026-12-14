@echo off
chcp 65001 >nul
title TB710FU WoA 原生 CPU 调频 PEP / 插槽 / GPU 占用率修复补丁 (2026-12-13)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0fix_pep_gpu.ps1" %*
set "RC=%ERRORLEVEL%"
echo.
if not "%RC%"=="0" (
    echo [FAILED] Exit code: %RC%
)
pause
exit /b %RC%
