@echo off
rem Builds the MJPEG test sender and the video pipeline self-test, then runs it.
rem Needs no PC1, no OBS and no administrator rights.
setlocal
call "D:\Visual Studio Prodotto\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"

if not exist fake_sender.exe (
    cl /nologo /std:c++20 /EHsc /W3 /Fe:fake_sender.exe fake_sender.cpp ^
       /link windowscodecs.lib ole32.lib ws2_32.lib >build_sender.log
    if errorlevel 1 (type build_sender.log & exit /b 1)
)

cl /nologo /std:c++20 /EHsc /W3 ^
   /I"..\source_[unknowncheats.me]_\CB111" ^
   /Fe:video_check.exe video_check.cpp ^
   "..\source_[unknowncheats.me]_\CB111\video.cpp" ^
   /link ws2_32.lib windowscodecs.lib ole32.lib >build_check.log
if errorlevel 1 (type build_check.log & exit /b 1)

video_check.exe
exit /b %errorlevel%
