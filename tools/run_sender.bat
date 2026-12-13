@echo off
setlocal
call "D:\Visual Studio Prodotto\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /W3 /Fe:fake_sender.exe fake_sender.cpp ^
   /link windowscodecs.lib ole32.lib ws2_32.lib >build.log
if errorlevel 1 (type build.log & exit /b 1)

set IP=%1
if "%IP%"=="" set IP=127.0.0.1
set PORT=%2
if "%PORT%"=="" set PORT=1234

fake_sender.exe %IP% %PORT% %3 %4
exit /b %errorlevel%
