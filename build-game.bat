@echo off
rem Builds csgc.dll and the game's start program, 32-bit, for Windows.
rem Needs Visual Studio 2022 with "Desktop development with C++", Git, and
rem the internet the first time (it downloads protobuf, Crypto++ and funchook).
rem The Steamworks SDK has to be in steamworks\sdk first, see README.md.
setlocal
cd /d "%~dp0"
if not exist "steamworks\sdk\public\steam\steam_api.h" (
    echo The Steamworks SDK is missing. README.md says where to get it.
    pause
    exit /b 1
)
cmake -S "tools\gc_root" -B build32 -G "Visual Studio 17 2022" -A Win32
if errorlevel 1 goto failed
cmake --build build32 --config Release
if errorlevel 1 goto failed
echo.
echo Done. The files are inside the build32 folder.
pause
exit /b 0
:failed
echo.
echo It did not build. The first error above says why.
pause
exit /b 1
