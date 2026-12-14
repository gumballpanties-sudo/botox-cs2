@echo off
rem motion blur math + shaders on a software gpu. usage: checks\motion_blur_test.bat
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul
cd /d "%~dp0.."
set OUT=%TEMP%\motion_blur_test
if not exist "%OUT%" mkdir "%OUT%"
python -c "import re,sys;s=open('core/features/screen/fx.cpp').read();open(sys.argv[1],'w').write('\n'.join(re.search(r'const char '+n+r'\[\] = .*?\x22;\n',s,re.S).group(0) for n in ('k_prelude','k_vertex')))" "%OUT%\prelude.h" || exit /b 1
cl /nologo /std:c++latest /EHsc /O2 /I "%OUT%" checks\motion_blur_test.cpp /Fo"%OUT%\\" /Fe"%OUT%\t.exe" /link d3d11.lib d3dcompiler.lib || exit /b 1
"%OUT%\t.exe"
