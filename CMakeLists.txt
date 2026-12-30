# SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.20)

project(BriansSoftwareWindows11
    VERSION 0.1.0
    DESCRIPTION "Clean-room Win32-compatible OS and Desktop Shell"
    LANGUAGES C CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    add_compile_options(/W4)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

option(BUILD_SHELL "Build the desktop shell and window manager prototype" ON)
option(BUILD_WIN32_LAYER "Build the clean-room Win32 API compatibility layer" ON)

add_library(bswin_net STATIC
    deps/BriansSoftwareNet/src/bs_net.c
    win32-layer/src/WinNetBridge.cpp
)
target_include_directories(bswin_net PUBLIC
    win32-layer/include
    deps/BriansSoftwareNet/include
)
target_compile_options(bswin_net PRIVATE -w)

if(BUILD_WIN32_LAYER)
    add_subdirectory(win32-layer)
endif()

if(BUILD_SHELL)
    add_subdirectory(shell)
endif()
