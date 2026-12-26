@echo off
title LukaUTE - QEMU Launcher

cd /d "%~dp0"

echo =====================================
echo       LukaUTE QEMU Launcher
echo =====================================
echo.

powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0run-qemu.ps1"

echo.
echo =====================================
echo QEMU launcher finished.
echo =====================================
pause