cmake_minimum_required(VERSION 3.20)
cmake_policy(SET CMP0091 NEW)

project(SwiftShot VERSION 1.1.14 LANGUAGES CXX)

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
    "SWIFTSHOT_VERSION_STR=\"${PROJECT_VERSION}\""
    "SWIFTSHOT_VERSION_WIDE=L\"${PROJECT_VERSION}\""
    SWIFTSHOT_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    SWIFTSHOT_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    SWIFTSHOT_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)

# ------------------------------------------------------------------------------
# Core static library (pure C++20, zero third-party deps, zero networking)
# ------------------------------------------------------------------------------
add_library(swiftshot_core STATIC
    src/core/Geometry.cpp
    src/core/Imaging.cpp
    src/core/Annotations.cpp
    src/core/ToolbarPositioner.cpp
    src/core/Settings.cpp
    src/core/UpdateManifest.cpp
)
target_include_directories(swiftshot_core PUBLIC "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(swiftshot_core PUBLIC shell32 ole32)

# ------------------------------------------------------------------------------
# Main GUI executable (SwiftShot.exe)
# ------------------------------------------------------------------------------
add_executable(SwiftShot WIN32
    src/app/Main.cpp
    src/app/ScreenCaptureService.cpp
    src/app/ImageExportService.cpp
    src/app/GlobalHotkeyService.cpp
    src/app/StartupRegistryService.cpp
    src/app/TrayIconService.cpp
    src/app/OverlayWindow.cpp
    src/app/SettingsWindow.cpp
    src/app/UpdateService.cpp
    src/app/SwiftShot.rc
    assets/app.manifest
)
target_link_libraries(SwiftShot PRIVATE
    swiftshot_core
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

set(SWIFTSHOT_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
file(MAKE_DIRECTORY "${SWIFTSHOT_GENERATED_DIR}")
set(SWIFTSHOT_PAYLOAD_BIN "${SWIFTSHOT_GENERATED_DIR}/SwiftShot.exe.bin")
configure_file(
    "${CMAKE_SOURCE_DIR}/src/installer/InstallerPayload.rc.in"
    "${SWIFTSHOT_GENERATED_DIR}/InstallerPayload.rc"
    @ONLY
)

add_custom_command(
    OUTPUT "${SWIFTSHOT_PAYLOAD_BIN}"
    COMMAND PackPayload "$<TARGET_FILE:SwiftShot>" "${SWIFTSHOT_PAYLOAD_BIN}"
    DEPENDS SwiftShot PackPayload
    VERBATIM
)
add_custom_target(SwiftShotPayload DEPENDS "${SWIFTSHOT_PAYLOAD_BIN}")

# ------------------------------------------------------------------------------
# Zero-click dark installer (SwiftShot-Setup.exe)
# ------------------------------------------------------------------------------
add_executable(SwiftShot-Setup WIN32
    src/installer/InstallerMain.cpp
    src/installer/InstallEngine.cpp
    src/installer/Installer.rc
    "${SWIFTSHOT_GENERATED_DIR}/InstallerPayload.rc"
    assets/app.manifest
)
add_dependencies(SwiftShot-Setup SwiftShotPayload)
target_include_directories(SwiftShot-Setup PRIVATE "${CMAKE_SOURCE_DIR}/src")
target_link_libraries(SwiftShot-Setup PRIVATE
    user32
    gdi32
    shell32
    ole32
    advapi32
    dwmapi
    cabinet
)

if(MSVC)
    foreach(_target IN ITEMS swiftshot_core SwiftShot SwiftShot-Setup)
        target_compile_options(${_target} PRIVATE
            $<$<CONFIG:Release>:/GL>
            $<$<CONFIG:Release>:/Gy>
            $<$<CONFIG:Release>:/Gw>
        )
    endforeach()
    set_target_properties(swiftshot_core PROPERTIES
        STATIC_LIBRARY_OPTIONS "$<$<CONFIG:Release>:/LTCG>"
    )
    target_link_options(swiftshot_core INTERFACE
        $<$<CONFIG:Release>:/LTCG>
        $<$<CONFIG:Release>:/OPT:REF>
        $<$<CONFIG:Release>:/OPT:ICF>
    )
    foreach(_target IN ITEMS SwiftShot SwiftShot-Setup)
        target_link_options(${_target} PRIVATE
            $<$<CONFIG:Release>:/LTCG>
            $<$<CONFIG:Release>:/OPT:REF>
            $<$<CONFIG:Release>:/OPT:ICF>
        )
    endforeach()
endif()

# ------------------------------------------------------------------------------
# Unit & privacy audit tests (CTest)
# ------------------------------------------------------------------------------
enable_testing()

add_executable(swiftshot_tests
    tests/CoreGeometryAndImagingTests.cpp
    tests/AnnotationsAndSettingsTests.cpp
    tests/UpdateManifestTests.cpp
    tests/PrivacyAuditTests.cpp
    tests/StressAndHardeningTests.cpp
)
target_link_libraries(swiftshot_tests PRIVATE swiftshot_core)
target_include_directories(swiftshot_tests PRIVATE "${CMAKE_SOURCE_DIR}/tests")
target_compile_definitions(swiftshot_tests PRIVATE
    "SWIFTSHOT_SOURCE_DIR=\"${CMAKE_SOURCE_DIR}\""
)

add_test(NAME swiftshot_tests COMMAND swiftshot_tests)
