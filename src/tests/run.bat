@echo off
setlocal
call "D:\Visual Studio Prodotto\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS ^
   /I".." /I"..\third_party\abcurves_lib" /I"..\third_party\abcurves_lib\include" ^
   /Fe:test_all.exe ^
   test_main.cpp test_hsv.cpp test_reassembler.cpp test_config.cpp ^
   test_valorant.cpp test_detector.cpp test_makcu_proto.cpp test_engine.cpp ^
   test_abcurves.cpp test_fade.cpp test_assist.cpp test_stream.cpp test_trail.cpp ^
   test_lock_policy.cpp ^
   ..\config.cpp ..\detector.cpp ..\engine_core.cpp ^
   ..\abcurves_lib.cpp ..\abcurves_session.cpp ..\assist_fade.cpp ^
   ..\aim_assist.cpp ..\aim_stream.cpp ^
   /link /SUBSYSTEM:CONSOLE winmm.lib >build.log
if errorlevel 1 (type build.log & exit /b 1)
test_all.exe
exit /b %errorlevel%
