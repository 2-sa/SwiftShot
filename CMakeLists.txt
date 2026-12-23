cmake_minimum_required(VERSION 3.20)
cmake_policy(SET CMP0091 NEW)

project(SnapZero VERSION 1.1.0 LANGUAGES CXX)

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
    src/core/Annotations.cpp
    src/core/ToolbarPositioner.cpp
    src/core/Settings.cpp
    src/core/UpdateManifest.cpp
)
target_include_directories(snapzero_core PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(snapzero_core PUBLIC shell32 ole32)

# ------------------------------------------------------------------------------
# Main GUI executable (SnapZero.exe)
# ------------------------------------------------------------------------------
add_executable(SnapZero WIN32
    src/app/Main.cpp
    src/app/ScreenCaptureService.cpp
    src/app/ImageExportService.cpp
    src/app/GlobalHotkeyService.cpp
    src/app/StartupRegistryService.cpp
    src/app/TrayIconService.cpp
    src/app/OverlayWindow.cpp
    src/app/SettingsWindow.cpp
    src/app/UpdateService.cpp
    src/app/SnapZero.rc
    assets/app.manifest
)
target_link_libraries(SnapZero PRIVATE
    snapzero_core
    user32
    gdi32
    shell32
    ole32
    oleaut32
    comdlg32
    shlwapi
    d2d1
    dwrite
    windowscodecs
    winhttp
    bcrypt
    advapi32
    dwmapi
)

# ------------------------------------------------------------------------------
# Payload packer (MSZIP via Windows Compression API)
# ------------------------------------------------------------------------------
add_executable(PackPayload tools/PackPayload.cpp)
target_link_libraries(PackPayload PRIVATE cabinet)

set(SNAPZERO_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${SNAPZERO_GENERATED_DIR}")
set(SNAPZERO_PAYLOAD_BIN "${SNAPZERO_GENERATED_DIR}/SnapZero.exe.bin")
configure_file(
    "${CMAKE_SOURCE_DIR}/src/installer/InstallerPayload.rc.in"
    "${SNAPZERO_GENERATED_DIR}/InstallerPayload.rc"
    @ONLY
)

add_custom_command(
    OUTPUT "${SNAPZERO_PAYLOAD_BIN}"
    COMMAND PackPayload "$<TARGET_FILE:SnapZero>" "${SNAPZERO_PAYLOAD_BIN}"
    DEPENDS SnapZero PackPayload
    VERBATIM
)
add_custom_target(SnapZeroPayload DEPENDS "${SNAPZERO_PAYLOAD_BIN}")

# ------------------------------------------------------------------------------
# Zero-click dark installer (SnapZero-Setup.exe)
# ------------------------------------------------------------------------------
add_executable(SnapZero-Setup WIN32
    src/installer/InstallerMain.cpp
    src/installer/InstallEngine.cpp
    src/installer/Installer.rc
    "${SNAPZERO_GENERATED_DIR}/InstallerPayload.rc"
    assets/app.manifest
)
add_dependencies(SnapZero-Setup SnapZeroPayload)
target_include_directories(SnapZero-Setup PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(SnapZero-Setup PRIVATE
    user32
    gdi32
    shell32
    ole32
    advapi32
    d2d1
    dwrite
    dwmapi
    windowscodecs
    cabinet
)

# ------------------------------------------------------------------------------
# Unit & privacy audit tests (CTest)
# ------------------------------------------------------------------------------
enable_testing()

add_executable(snapzero_tests
    tests/CoreGeometryAndImagingTests.cpp
    tests/AnnotationsAndSettingsTests.cpp
    tests/UpdateManifestTests.cpp
    tests/PrivacyAuditTests.cpp
    tests/StressAndHardeningTests.cpp
)
target_link_libraries(snapzero_tests PRIVATE snapzero_core)
target_include_directories(snapzero_tests PRIVATE "${CMAKE_SOURCE_DIR}/tests")
target_compile_definitions(snapzero_tests PRIVATE
    "SNAPZERO_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\""
)

add_test(NAME snapzero_tests COMMAND snapzero_tests)
