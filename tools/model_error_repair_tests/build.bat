@echo off
rem Builds and runs the model error repair tests (32-bit, like the game).
setlocal
cd /d "%~dp0"
set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
call "%VCVARS%" x86 >nul 2>nul
if errorlevel 1 (
  echo Could not find the Visual Studio build tools.
  exit /b 1
)
cl /nologo /std:c++17 /EHsc /W4 /D_CRT_SECURE_NO_WARNINGS /O2 model_error_repair_tests.cpp /Fe:model_error_repair_tests.exe >build_output.txt 2>&1
if errorlevel 1 (
  type build_output.txt
  echo BUILD FAILED
  exit /b 1
)
type build_output.txt
"%~dp0model_error_repair_tests.exe" %*
exit /b %errorlevel%
