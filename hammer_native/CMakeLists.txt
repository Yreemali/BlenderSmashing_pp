cmake_minimum_required(VERSION 3.20)
project(hammer_native LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets OpenGL OpenGLWidgets)
find_package(OpenGL REQUIRED)
find_package(ZLIB REQUIRED)

set(SOURCE_CORE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../source_core")

# Build clean-room source_core static library directly (zero Python/Blender dependency!)
add_library(source_core_native STATIC
  "${SOURCE_CORE_DIR}/src/vmf.cpp"
  "${SOURCE_CORE_DIR}/src/uv220.cpp"
  "${SOURCE_CORE_DIR}/src/brush.cpp"
  "${SOURCE_CORE_DIR}/src/disp.cpp"
  "${SOURCE_CORE_DIR}/src/check.cpp"
  "${SOURCE_CORE_DIR}/src/fgd.cpp"
  "${SOURCE_CORE_DIR}/src/assets.cpp"
  "${SOURCE_CORE_DIR}/src/bsp.cpp"
)
target_include_directories(source_core_native PUBLIC "${SOURCE_CORE_DIR}/include")
target_link_libraries(source_core_native PUBLIC ZLIB::ZLIB)

# Native C++20 Source BSP v20 compilers built alongside the editor
add_executable(vbsp "${SOURCE_CORE_DIR}/compilers/vbsp_main.cpp")
target_link_libraries(vbsp PRIVATE source_core_native)

add_executable(vvis "${SOURCE_CORE_DIR}/compilers/vvis_main.cpp")
target_link_libraries(vvis PRIVATE source_core_native)

add_executable(vrad "${SOURCE_CORE_DIR}/compilers/vrad_main.cpp")
target_link_libraries(vrad PRIVATE source_core_native)

# Native C++20 Clean-Room Hammer++ Editor (Qt6 + OpenGL 3.3 Core)
add_executable(hammer_native
  src/main.cpp
  src/map/map_document.hpp
  src/map/map_document.cpp
  src/geom/mesh_to_brush.hpp
  src/geom/mesh_to_brush.cpp
  src/render/gl_scene.hpp
  src/render/gl_scene.cpp
  src/ui/viewport_2d.hpp
  src/ui/viewport_2d.cpp
  src/ui/viewport_3d.hpp
  src/ui/viewport_3d.cpp
  src/ui/dialogs.hpp
  src/ui/dialogs.cpp
  src/ui/browsers.hpp
  src/ui/browsers.cpp
  src/ui/main_window.hpp
  src/ui/main_window.cpp
)
target_include_directories(hammer_native PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_link_libraries(hammer_native PRIVATE
  source_core_native
  Qt6::Core
  Qt6::Gui
  Qt6::Widgets
  Qt6::OpenGL
  Qt6::OpenGLWidgets
  OpenGL::GL
)
if(NOT MSVC)
  target_compile_options(hammer_native PRIVATE -Wall -Wextra -Wno-unused-parameter)
endif()
