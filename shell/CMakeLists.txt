# SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.20)

find_package(OpenGL REQUIRED)

find_package(SDL2 QUIET)
if(NOT SDL2_FOUND)
    add_subdirectory(${CMAKE_SOURCE_DIR}/ThirdParty/SDL ${CMAKE_BINARY_DIR}/ThirdParty/SDL EXCLUDE_FROM_ALL)
endif()

set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/ThirdParty/imgui)

add_library(imgui_sdl2 STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)

target_include_directories(imgui_sdl2 PUBLIC
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)

if(TARGET SDL2::SDL2)
    target_link_libraries(imgui_sdl2 PUBLIC SDL2::SDL2 OpenGL::GL)
else()
    target_link_libraries(imgui_sdl2 PUBLIC SDL2 OpenGL::GL)
endif()

add_executable(brians_shell
    src/main.cpp
    src/DesktopShell.cpp
)

target_include_directories(brians_shell PRIVATE include)
target_link_libraries(brians_shell PRIVATE imgui_sdl2)
