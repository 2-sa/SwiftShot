cmake_minimum_required(VERSION 3.20)
cmake_policy(SET CMP0091 NEW)

project(SnapZero VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/W4 /utf-8 /permissive-)
endif()

add_compile_definitions(
    NOMINMAX
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    "SNAPZERO_VERSION_STR=\"${PROJECT_VERSION}\""
    "SNAPZERO_VERSION_WIDE=L\"${PROJECT_VERSION}\""
    SNAPZERO_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    SNAPZERO_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    SNAPZERO_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)

# ------------------------------------------------------------------------------
# Core static library (pure C++20, zero third-party deps, zero networking)
# ------------------------------------------------------------------------------
add_library(snapzero_core STATIC
    src/core/Geometry.cpp
    src/core/Imaging.cpp
)
target_include_directories(snapzero_core PUBLIC "${CMAKE_SOURCE_DIR}/src")

# ------------------------------------------------------------------------------
# Unit tests (CTest)
# ------------------------------------------------------------------------------
enable_testing()

add_executable(snapzero_tests
    tests/CoreGeometryAndImagingTests.cpp
)
target_link_libraries(snapzero_tests PRIVATE snapzero_core)
target_include_directories(snapzero_tests PRIVATE "${CMAKE_SOURCE_DIR}/tests")
target_compile_definitions(snapzero_tests PRIVATE
    "SNAPZERO_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\""
)

add_test(NAME snapzero_tests COMMAND snapzero_tests)
