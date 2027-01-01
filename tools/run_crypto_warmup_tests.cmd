@echo off
rem Builds and runs the crypto warm-up tests (22 Dec 2026) as 32-bit programs, like the game.
rem Needs Visual Studio 2022 Build Tools. Builds into %TEMP%\csgc_crypto_warmup_tests, never into the GC folder.
setlocal
set "HERE=%~dp0"
set "OUT=%TEMP%\csgc_crypto_warmup_tests"
if not exist "%OUT%" mkdir "%OUT%"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" >nul
if errorlevel 1 (
    echo Could not set up the 32-bit compiler.
    exit /b 2
)
pushd "%OUT%"
cl /nologo /EHsc /O2 /MT /W3 /LD "%HERE%crypto_warmup_test_dll.cpp" /Fe:crypto_warmup_test_dll.dll bcrypt.lib >build.log 2>&1
if errorlevel 1 goto failed
cl /nologo /EHsc /O2 /MT /W3 "%HERE%crypto_warmup_tests.cpp" "%HERE%..\crypto_warmup.cpp" /Fe:crypto_warmup_tests.exe bcrypt.lib >>build.log 2>&1
if errorlevel 1 goto failed
".\crypto_warmup_tests.exe"
set "RESULT=%errorlevel%"
popd
exit /b %RESULT%
:failed
type build.log
popd
exit /b 2
