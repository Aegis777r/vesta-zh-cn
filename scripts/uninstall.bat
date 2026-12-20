@echo off
setlocal
set "PWSH="
for /f "delims=" %%I in ('where pwsh.exe 2^>nul') do (
    set "PWSH=%%I"
    goto :found
)
if exist "%ProgramFiles%\PowerShell\7\pwsh.exe" set "PWSH=%ProgramFiles%\PowerShell\7\pwsh.exe"
:found
if not defined PWSH (
    echo [ERROR] PowerShell 7 (pwsh.exe) not found. Please install PowerShell 7.
    pause
    exit /b 1
)
"%PWSH%" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0uninstall.ps1" %*
pause
