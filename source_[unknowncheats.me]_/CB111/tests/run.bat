@echo off
setlocal
call "D:\Visual Studio Prodotto\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /W3 /I".." /Fe:test_all.exe ^
   test_main.cpp test_hsv.cpp test_reassembler.cpp test_config.cpp ^
   test_valorant.cpp test_detector.cpp test_makcu_proto.cpp test_engine.cpp ^
   ..\config.cpp ..\detector.cpp ..\engine_core.cpp ^
   /link /SUBSYSTEM:CONSOLE >build.log
if errorlevel 1 (type build.log & exit /b 1)
test_all.exe
exit /b %errorlevel%
