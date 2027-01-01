@echo off
rem Builds and runs the drawing buffers tests (32-bit, like the game).
rem Copies the real files from the GC folder first, so the real code is tested.
setlocal
cd /d "%~dp0"
copy /y "..\..\client_queued_buffers.cpp" . >nul
copy /y "..\..\client_queued_buffers.h" . >nul
copy /y "..\..\client_queued_buffers_place.h" . >nul
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
if not exist "%VCVARS%" set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat"
call "%VCVARS%" x86 >nul
if errorlevel 1 (
  echo Could not find the Visual Studio build tools.
  exit /b 1
)
cl /nologo /std:c++17 /EHsc /W4 /D_CRT_SECURE_NO_WARNINGS /O2 /I. queued_buffers_tests.cpp /Fe:queued_buffers_tests.exe >build_output.txt 2>&1
if errorlevel 1 (
  type build_output.txt
  echo BUILD FAILED
  exit /b 1
)
type build_output.txt
"%~dp0queued_buffers_tests.exe"
exit /b %errorlevel%
