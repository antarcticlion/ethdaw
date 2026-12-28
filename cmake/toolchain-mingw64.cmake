# MinGW-w64 x86_64 Windows Cross-Compilation Toolchain for ETHDAW_R1
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)

if(EXISTS "$ENV{HOME}/.local/mingw64/usr/bin/x86_64-w64-mingw32-g++")
    set(CMAKE_C_COMPILER   "$ENV{HOME}/.local/mingw64/usr/bin/x86_64-w64-mingw32-gcc")
    set(CMAKE_CXX_COMPILER "$ENV{HOME}/.local/mingw64/usr/bin/x86_64-w64-mingw32-g++")
    set(CMAKE_RC_COMPILER  "$ENV{HOME}/.local/mingw64/usr/bin/x86_64-w64-mingw32-windres")
else()
    set(CMAKE_C_COMPILER   x86_64-w64-mingw32-gcc)
    set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
    set(CMAKE_RC_COMPILER  x86_64-w64-mingw32-windres)
endif()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)

set(CMAKE_SHARED_LINKER_FLAGS_INIT "-static -static-libgcc -static-libstdc++")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "-static -static-libgcc -static-libstdc++")
set(CMAKE_EXE_LINKER_FLAGS_INIT    "-static -static-libgcc -static-libstdc++")
