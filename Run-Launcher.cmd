@echo off
@rem Launcher - Run-Launcher.cmd
@rem "<github.com/jdlugosz/Launcher> - © 2026 John Długosz. See LICENSE.txt."

setlocal
if "%~1"=="" (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\run-installed-launcher.ps1"
) else (
    powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\run-installed-launcher.ps1" -ConfigurationPath "%~1"
)
exit /b %errorlevel%
