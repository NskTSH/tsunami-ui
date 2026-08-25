@echo off
REM Build and run TsunamiSimUI from the MinGW presets.
REM Usage: build_and_run.bat [debug|release]
REM
REM Set QT_ROOT_DIR to the Qt 6 MinGW kit first, and have the kit's compiler
REM and Ninja on PATH. The presets read the same variable, so the kit is never
REM written into the repository.

set BUILD_TYPE=%1
if "%BUILD_TYPE%"=="" set BUILD_TYPE=release

if "%QT_ROOT_DIR%"=="" (
    echo QT_ROOT_DIR is not set. Point it at the Qt 6 MinGW kit, for example:
    echo     set QT_ROOT_DIR=C:\Qt\6.11.0\mingw_64
    exit /b 1
)

set PRESET=windows-mingw-x64-%BUILD_TYPE%
set BUILD_DIR=out\build\%PRESET%

echo === TsunamiSimUI Build (%BUILD_TYPE%) ===
echo Qt: %QT_ROOT_DIR%

set PATH=%QT_ROOT_DIR%\bin;%PATH%

REM Configure
if not exist %BUILD_DIR% (
    echo Configuring...
    cmake --preset %PRESET%
    if errorlevel 1 (
        echo Configuration failed!
        exit /b 1
    )
)

REM Build
echo Building...
cmake --build %BUILD_DIR%
if errorlevel 1 (
    echo Build failed!
    exit /b 1
)

REM Deploy Qt DLLs if not yet done
if not exist "%BUILD_DIR%\Qt6Core.dll" (
    echo Deploying Qt DLLs...
    "%QT_ROOT_DIR%\bin\windeployqt.exe" %BUILD_DIR%\TsunamiSimUI.exe
)

REM Run
echo === Running TsunamiSimUI ===
start "" %BUILD_DIR%\TsunamiSimUI.exe
