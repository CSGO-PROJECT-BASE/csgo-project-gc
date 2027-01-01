@echo off
rem Builds and runs the memory breakdown tests (32-bit, like the game).
rem Copies the real files from the GC folder first, so the real code is tested.
setlocal
cd /d "%~dp0"
copy /y "..\..\client_error_note.cpp" . >nul
copy /y "..\..\client_error_note.h" . >nul
copy /y "..\..\client_memory_breakdown.h" . >nul
copy /y "..\..\composite_fix.h" . >nul
copy /y "..\..\error_note_rules.h" . >nul
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
if not exist "%VCVARS%" set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat"
call "%VCVARS%" x86 >nul
if errorlevel 1 (
  echo Could not find the Visual Studio build tools.
  exit /b 1
)
cl /nologo /std:c++17 /EHsc /W4 /wd4244 /D_CRT_SECURE_NO_WARNINGS /O2 /I. memory_breakdown_tests.cpp /Fe:memory_breakdown_tests.exe >build_output.txt 2>&1
if errorlevel 1 (
  type build_output.txt
  echo BUILD FAILED
  exit /b 1
)
type build_output.txt
"%~dp0memory_breakdown_tests.exe"
exit /b %errorlevel%
