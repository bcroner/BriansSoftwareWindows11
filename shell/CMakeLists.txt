# SPDX-License-Identifier: AGPL-3.0-or-later
cmake_minimum_required(VERSION 3.20)

find_package(OpenGL REQUIRED)
include(FetchContent)

# A local checkout in ThirdParty/ is used when there is one; otherwise the exact
# release named here is downloaded.
if(EXISTS ${CMAKE_SOURCE_DIR}/ThirdParty/imgui/imgui.cpp)
    set(IMGUI_DIR ${CMAKE_SOURCE_DIR}/ThirdParty/imgui)
else()
    FetchContent_Declare(imgui GIT_REPOSITORY https://github.com/ocornut/imgui.git GIT_TAG v1.91.8 GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(imgui) # has no CMakeLists.txt: this only downloads it
    set(IMGUI_DIR ${imgui_SOURCE_DIR})
endif()

find_package(SDL2 QUIET)
if(NOT SDL2_FOUND)
    if(EXISTS ${CMAKE_SOURCE_DIR}/ThirdParty/SDL/CMakeLists.txt)
        add_subdirectory(${CMAKE_SOURCE_DIR}/ThirdParty/SDL ${CMAKE_BINARY_DIR}/ThirdParty/SDL EXCLUDE_FROM_ALL)
    else()
        FetchContent_Declare(SDL2 GIT_REPOSITORY https://github.com/libsdl-org/SDL.git GIT_TAG release-2.30.11 GIT_SHALLOW TRUE)
        FetchContent_MakeAvailable(SDL2)
    endif()
endif()

add_library(imgui_sdl2 STATIC
    ${IMGUI_DIR}/imgui.cpp
    ${IMGUI_DIR}/imgui_draw.cpp
    ${IMGUI_DIR}/imgui_tables.cpp
    ${IMGUI_DIR}/imgui_widgets.cpp
    ${IMGUI_DIR}/backends/imgui_impl_sdl2.cpp
    ${IMGUI_DIR}/backends/imgui_impl_opengl3.cpp
)

target_include_directories(imgui_sdl2 SYSTEM PUBLIC
    ${IMGUI_DIR}
    ${IMGUI_DIR}/backends
)
target_compile_options(imgui_sdl2 PRIVATE -w)

if(TARGET SDL2::SDL2)
    target_link_libraries(imgui_sdl2 PUBLIC SDL2::SDL2 OpenGL::GL)
else()
    target_include_directories(imgui_sdl2 SYSTEM PUBLIC ${SDL2_INCLUDE_DIRS})
    target_link_libraries(imgui_sdl2 PUBLIC ${SDL2_LIBRARIES} OpenGL::GL)
endif()

add_executable(brians_shell
    src/main.cpp
    src/DesktopShell.cpp
)

target_include_directories(brians_shell PRIVATE include)
target_link_libraries(brians_shell PRIVATE imgui_sdl2)
