@echo off
REM Build script for rojan receiver
setlocal enabledelayedexpansion

set "PROJECT_DIR=%~dp0"
cd /d "!PROJECT_DIR!"

REM Try to find and use a C++ compiler
if exist "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC\*\bin\Hostx64\x64\cl.exe" (
    for /f "delims=" %%D in ('dir /b /o -d "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\MSVC"') do (
        set "MSVC_VERSION=%%D"
        goto :found_msvc
    )
)

if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC\*\bin\Hostx64\x64\cl.exe" (
    for /f "delims=" %%D in ('dir /b /o -d "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC"') do (
        set "MSVC_VERSION=%%D"
        goto :found_msvc
    )
)

:found_msvc
if not defined MSVC_VERSION (
    echo CMake not found and no MSVC compiler detected.
    echo Please install Visual Studio Build Tools or Community Edition.
    exit /b 1
)

echo Found MSVC compiler
echo Building receiver...

REM Compile receiver and its discovery responder.
cl.exe /std:c++20 /EHsc /O2 receiver.cpp discovery_responder.cpp /link ws2_32.lib /OUT:receiver.exe

if !errorlevel! equ 0 (
    echo.
    echo Build successful!
    echo Executable: receiver.exe
    echo.
    echo To run the receiver on 127.0.0.1:50000 for 60 seconds:
    echo   receiver.exe 127.0.0.1 50000 - 60
) else (
    echo Build failed with error code !errorlevel!
    exit /b 1
)
