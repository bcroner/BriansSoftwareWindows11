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

add_executable(win32_layer_test ${CMAKE_SOURCE_DIR}/tests/win32_layer_test.cpp)
target_link_libraries(win32_layer_test PRIVATE brians_win32 bswin_net)

add_test(NAME win32_hello COMMAND win32_hello)
add_test(NAME pe_inspect COMMAND pe_inspect)
# Give the parser a real program when tools/build_iso_and_run.sh has produced one.
set(BUILT_PROGRAM ${CMAKE_SOURCE_DIR}/build/kernel/isodir/boot/system/hello.exe)
if(EXISTS ${BUILT_PROGRAM})
    add_test(NAME win32_layer COMMAND win32_layer_test ${BUILT_PROGRAM})
else()
    add_test(NAME win32_layer COMMAND win32_layer_test)
endif()
