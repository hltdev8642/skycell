@echo off
:: bootstrap.bat — One-shot configure + build for SkyCell.
:: Requires:
::   - Visual Studio 2022 (v143 toolset) in PATH, or run from VS Developer CMD
::   - vcpkg installed and VCPKG_ROOT environment variable set
::   - CMake 3.26+ in PATH

setlocal EnableDelayedExpansion

IF NOT DEFINED VCPKG_ROOT (
    echo [ERROR] VCPKG_ROOT is not set. Set it to your vcpkg installation directory.
    echo Example:  set VCPKG_ROOT=C:\dev\vcpkg
    pause
    exit /b 1
)

set BUILD_DIR=build
set BUILD_TYPE=Release
set VCPKG_FORCE_SYSTEM_BINARIES=1

echo [SkyCell] Installing vcpkg dependencies (fmt, spdlog, rapidcsv)...
vcpkg install fmt spdlog rapidcsv --triplet x64-windows-static-md

IF %ERRORLEVEL% NEQ 0 (
    echo [ERROR] vcpkg dependency install failed.
    pause
    exit /b %ERRORLEVEL%
)

echo [SkyCell] Configuring with CMake (vcpkg toolchain)...
cmake -B %BUILD_DIR% -S . ^
    -G "Visual Studio 17 2022" -A x64 ^
    -DCMAKE_BUILD_TYPE=%BUILD_TYPE% ^
    -DCMAKE_TOOLCHAIN_FILE="%VCPKG_ROOT%\scripts\buildsystems\vcpkg.cmake" ^
    -DVCPKG_MANIFEST_MODE=OFF ^
    -DVCPKG_TARGET_TRIPLET=x64-windows-static-md

IF %ERRORLEVEL% NEQ 0 (
    echo [ERROR] CMake configure failed.
    pause
    exit /b %ERRORLEVEL%
)

echo [SkyCell] Building...
cmake --build %BUILD_DIR% --config %BUILD_TYPE% --parallel

IF %ERRORLEVEL% NEQ 0 (
    echo [ERROR] Build failed.
    pause
    exit /b %ERRORLEVEL%
)

echo.
echo [SkyCell] Build succeeded!
echo Output: %BUILD_DIR%\plugin\%BUILD_TYPE%\SkyCell.dll
echo Deployed to: Data\SKSE\Plugins\SkyCell.dll
pause
