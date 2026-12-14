@echo off
rem Launch CB.exe. Windows asks for elevation because the executable's manifest
rem requests administrator; this script only starts it and needs no privileges.
setlocal
set "CB_EXE=%~dp0source_[unknowncheats.me]_\CB111\x64\Release\CB.exe"

if not exist "%CB_EXE%" (
    echo CB.exe not found:
    echo   %CB_EXE%
    echo.
    echo Build it first:
    echo   "D:\Visual Studio Prodotto\MSBuild\Current\Bin\MSBuild.exe" "%~dp0source_[unknowncheats.me]_\CB111\CB.vcxproj" /p:Configuration=Release /p:Platform=x64
    echo.
    pause
    exit /b 1
)

start "" "%CB_EXE%"
exit /b 0
