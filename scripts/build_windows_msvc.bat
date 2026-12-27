@echo off
setlocal
REM Build Earth (ETHDAW_R1) natively on Windows with CMake + MSVC / Ninja + Qt5/Qt6
REM Usage: scripts\build_windows_msvc.bat [Qt_CMAKE_PREFIX_PATH]

set BUILD_DIR=build-win-msvc
if not "%~1"=="" (
    cmake -B %BUILD_DIR% -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="%~1"
) else (
    cmake -B %BUILD_DIR% -DCMAKE_BUILD_TYPE=Release
)
if errorlevel 1 exit /b 1

cmake --build %BUILD_DIR% --config Release --parallel
if errorlevel 1 exit /b 1

ctest --test-dir %BUILD_DIR% -C Release --output-on-failure
endlocal
