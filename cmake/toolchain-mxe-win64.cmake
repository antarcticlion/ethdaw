# CMake toolchain for cross-compiling ETHDAW_R1 from Linux/WSL2 to Windows x64 via MXE / MinGW-w64
# Example:
#   cmake -B build-win64 -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mxe-win64.cmake -DMXE_ROOT=/opt/mxe
#   cmake --build build-win64 -j

set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(NOT DEFINED MXE_ROOT)
    if(DEFINED ENV{MXE_ROOT})
        set(MXE_ROOT "$ENV{MXE_ROOT}")
    else()
        set(MXE_ROOT "/opt/mxe")
    endif()
endif()

set(MXE_TARGET "x86_64-w64-mingw32.static" CACHE STRING "MXE target triplet")
set(MXE_PREFIX "${MXE_ROOT}/usr/${MXE_TARGET}")

set(CMAKE_C_COMPILER   "${MXE_ROOT}/usr/bin/${MXE_TARGET}-gcc")
set(CMAKE_CXX_COMPILER "${MXE_ROOT}/usr/bin/${MXE_TARGET}-g++")
set(CMAKE_RC_COMPILER  "${MXE_ROOT}/usr/bin/${MXE_TARGET}-windres")

set(CMAKE_FIND_ROOT_PATH "${MXE_PREFIX}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
