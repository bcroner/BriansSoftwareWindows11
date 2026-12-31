# SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.20)

project(BriansSoftwareWindows11
    VERSION 0.2.0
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

if(BUILD_WIN32_LAYER)
    if(WIN32)
        message(FATAL_ERROR "The Win32 layer brings the Win32 API to macOS and Linux; Windows already has it. Use -DBUILD_WIN32_LAYER=OFF.")
    endif()
    if(NOT EXISTS ${CMAKE_SOURCE_DIR}/deps/BriansSoftwareNet/src/bs_net.c)
        message(FATAL_ERROR "deps/BriansSoftwareNet is empty. Run: git submodule update --init")
    endif()

    # The shared stack is another repository, so its warnings are not ours to fix.
    add_library(bs_net STATIC deps/BriansSoftwareNet/src/bs_net.c)
    target_include_directories(bs_net SYSTEM PUBLIC deps/BriansSoftwareNet/include)
    target_compile_options(bs_net PRIVATE -w)

    add_library(bswin_net STATIC win32-layer/src/WinNetBridge.cpp)
    target_include_directories(bswin_net PUBLIC win32-layer/include)
    target_link_libraries(bswin_net PUBLIC bs_net)

    enable_testing()
    add_subdirectory(win32-layer)
endif()

if(BUILD_SHELL)
    add_subdirectory(shell)
endif()
