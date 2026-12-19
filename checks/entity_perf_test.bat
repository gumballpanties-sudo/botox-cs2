@echo off
rem entity slot walk + schema lookup, same results + timing. usage: checks\entity_perf_test.bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0.."
set OUT=%TEMP%\entity_perf_test
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /std:c++latest /EHsc /O2 /MD /utf-8 /bigobj /D NDEBUG /I ext\freetype\include checks\entity_perf_test.cpp /Fo"%OUT%\\" /Fe"%OUT%\t.exe" /link user32.lib || exit /b 1
"%OUT%\t.exe"
