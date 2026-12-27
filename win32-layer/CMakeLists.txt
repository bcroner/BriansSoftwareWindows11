# SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.20)

add_library(brians_win32 STATIC
    src/kernel32.cpp
    src/user32.cpp
    src/pe_loader.cpp
)

target_include_directories(brians_win32 PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

if(UNIX)
    find_package(Threads REQUIRED)
    target_link_libraries(brians_win32 PUBLIC Threads::Threads)
endif()

add_executable(win32_hello src/sample_win32_app.cpp)
target_link_libraries(win32_hello PRIVATE brians_win32)

add_executable(pe_inspect src/pe_inspect.cpp)
target_link_libraries(pe_inspect PRIVATE brians_win32)
