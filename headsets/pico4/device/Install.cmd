@echo off
setlocal
set "P4MODE=Install"
set "P4FOLDER=%~dp0"
powershell.exe -NoProfile -Command "try { & ([scriptblock]::Create([IO.File]::ReadAllText((Join-Path $env:P4FOLDER 'Launch.ps1')))) } catch { Write-Host $_; exit 1 }"
if errorlevel 1 echo Operation failed. Check USB debugging, root and Wi-Fi.
pause
