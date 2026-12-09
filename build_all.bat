@echo off
rem Builds CADscout Lite and stages the program with all its files in build\package\Lite.
rem Run from anywhere: build_all.bat
cd /d "%~dp0"

echo === 0/2 Configuring (reads the version from vcpkg.json) ===
cmake -S . -B build >nul
if errorlevel 1 (
    echo CONFIGURE FAILED. Run "cmake -S . -B build" to see the reason.
    exit /b 1
)
set /p VERSION=<build\version.txt
echo Version %VERSION%

echo === 1/2 Building CADscoutLite ===
cmake --build build --config Release --target CADscoutLite
if errorlevel 1 (
    echo BUILD FAILED. If CADscoutLite.exe is open, close it and run this again.
    exit /b 1
)

echo === 2/2 Staging the package ===
rem Start from an empty folder, so files of earlier builds (renamed or removed DLLs) never end up in the package.
if exist build\package rmdir /s /q build\package
cmake --install build --config Release --prefix build\package\Lite --component Lite >nul || exit /b 1
echo Done: CADscout Lite is built and staged in build\package\Lite (version %VERSION%).
