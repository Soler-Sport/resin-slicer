cmake_minimum_required(VERSION 3.21)
project(resin_slicer VERSION 0.1.11 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /EHsc)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

option(RS_BUILD_APP "Build the Qt GUI application" ON)
option(RS_BUILD_TESTS "Build the test suite" ON)

find_package(Threads REQUIRED)

# STEP import through OpenCASCADE, when it is installed (build_msvc.bat points at C:\Tools\occt-8.0.2); without it the
# build stays as it was and .step/.stp are not offered.
option(RS_WITH_OCCT "STEP import through OpenCASCADE, if found" ON)
if(RS_WITH_OCCT)
  find_package(OpenCASCADE CONFIG QUIET)
endif()

add_subdirectory(core)
add_subdirectory(cli)

if(RS_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

if(RS_BUILD_APP)
  find_package(Qt6 COMPONENTS Core Gui Widgets OpenGLWidgets QUIET)
  if(Qt6_FOUND)
    add_subdirectory(app)
  else()
    message(STATUS "Qt6 not found: GUI application is skipped (set CMAKE_PREFIX_PATH)")
  endif()
endif()
