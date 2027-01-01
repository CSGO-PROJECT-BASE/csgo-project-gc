@echo off
rem Builds and runs the quick memory check's tests (32-bit).
setlocal
cd /d "%~dp0"
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
call "%VCVARS%" x86 >nul 2>nul
if errorlevel 1 (echo Could not find the Visual Studio build tools. & exit /b 1)
if exist work rd /s /q work
md work
cl /nologo /std:c++17 /EHsc /W3 /D_CRT_SECURE_NO_WARNINGS /O2 quick_memory_tests.cpp /Fo:work\ /Fe:work\quick_memory_tests.exe >work\build_output.txt 2>&1
if errorlevel 1 (type work\build_output.txt & echo BUILD FAILED & exit /b 1)
"work\quick_memory_tests.exe"
exit /b %errorlevel%
