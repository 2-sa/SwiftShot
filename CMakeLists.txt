cmake_minimum_required(VERSION 3.20)
cmake_policy(SET CMP0091 NEW)

if(CMAKE_HOST_APPLE)
    if(NOT DEFINED CMAKE_OSX_ARCHITECTURES OR CMAKE_OSX_ARCHITECTURES STREQUAL "")
        set(CMAKE_OSX_ARCHITECTURES "arm64" CACHE STRING "Build architectures for macOS")
    endif()
    if(NOT DEFINED CMAKE_OSX_DEPLOYMENT_TARGET OR CMAKE_OSX_DEPLOYMENT_TARGET STREQUAL "")
        set(CMAKE_OSX_DEPLOYMENT_TARGET "14.0" CACHE STRING "Minimum macOS deployment target")
    endif()
endif()

project(SwiftShot VERSION 1.1.14 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(APPLE)
    enable_language(OBJCXX)
    set(CMAKE_OBJCXX_STANDARD 20)
    set(CMAKE_OBJCXX_STANDARD_REQUIRED ON)
    set(CMAKE_OBJCXX_EXTENSIONS OFF)
endif()

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/W4 /utf-8 /permissive-)
endif()

add_compile_definitions(
    "SWIFTSHOT_VERSION_STR=\"${PROJECT_VERSION}\""
    SWIFTSHOT_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    SWIFTSHOT_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    SWIFTSHOT_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)

if(WIN32)
    add_compile_definitions(
        NOMINMAX
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        "SWIFTSHOT_VERSION_WIDE=L\"${PROJECT_VERSION}\""
    )
endif()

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
if(WIN32)
    target_link_libraries(swiftshot_core PUBLIC shell32 ole32)
elseif(APPLE)
    target_compile_options(swiftshot_core PRIVATE -Wall -Wextra)
endif()

if(WIN32)
    # --------------------------------------------------------------------------
    # Main GUI executable (SwiftShot.exe)
    # --------------------------------------------------------------------------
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

    # --------------------------------------------------------------------------
    # Payload packer (MSZIP via Windows Compression API)
    # --------------------------------------------------------------------------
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

    # --------------------------------------------------------------------------
    # Zero-click dark installer (SwiftShot-Setup.exe)
    # --------------------------------------------------------------------------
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
        d2d1
        dwrite
        dwmapi
        windowscodecs
        cabinet
    )
elseif(APPLE)
    # --------------------------------------------------------------------------
    # macOS arm64 application bundle (SwiftShot.app)
    # --------------------------------------------------------------------------
    set(SWIFTSHOT_GENERATED_DIR "${CMAKE_BINARY_DIR}/generated")
    file(MAKE_DIRECTORY "${SWIFTSHOT_GENERATED_DIR}")
    set(SWIFTSHOT_ICON_PNG "${CMAKE_SOURCE_DIR}/assets/SwiftShot.png")
    set(SWIFTSHOT_ICONSET_DIR "${SWIFTSHOT_GENERATED_DIR}/SwiftShot.iconset")
    set(SWIFTSHOT_ICNS "${SWIFTSHOT_GENERATED_DIR}/SwiftShot.icns")

    add_custom_command(
        OUTPUT "${SWIFTSHOT_ICNS}"
        COMMAND "${CMAKE_COMMAND}" -E rm -rf "${SWIFTSHOT_ICONSET_DIR}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${SWIFTSHOT_ICONSET_DIR}"
        COMMAND /usr/bin/sips -z 16 16     "${SWIFTSHOT_ICON_PNG}" --out "${SWIFTSHOT_ICONSET_DIR}/icon_16x16.png"
        COMMAND /usr/bin/sips -z 32 32     "${SWIFTSHOT_ICON_PNG}" --out "${SWIFTSHOT_ICONSET_DIR}/icon_16x16@2x.png"
        COMMAND /usr/bin/sips -z 32 32     "${SWIFTSHOT_ICON_PNG}" --out "${SWIFTSHOT_ICONSET_DIR}/icon_32x32.png"
        COMMAND /usr/bin/sips -z 64 64     "${SWIFTSHOT_ICON_PNG}" --out "${SWIFTSHOT_ICONSET_DIR}/icon_32x32@2x.png"
        COMMAND /usr/bin/sips -z 128 128   "${SWIFTSHOT_ICON_PNG}" --out "${SWIFTSHOT_ICONSET_DIR}/icon_128x128.png"
        COMMAND /usr/bin/sips -z 256 256   "${SWIFTSHOT_ICON_PNG}" --out "${SWIFTSHOT_ICONSET_DIR}/icon_128x128@2x.png"
        COMMAND /usr/bin/sips -z 256 256   "${SWIFTSHOT_ICON_PNG}" --out "${SWIFTSHOT_ICONSET_DIR}/icon_256x256.png"
        COMMAND /usr/bin/sips -z 512 512   "${SWIFTSHOT_ICON_PNG}" --out "${SWIFTSHOT_ICONSET_DIR}/icon_256x256@2x.png"
        COMMAND /usr/bin/sips -z 512 512   "${SWIFTSHOT_ICON_PNG}" --out "${SWIFTSHOT_ICONSET_DIR}/icon_512x512.png"
        COMMAND /usr/bin/sips -z 1024 1024 "${SWIFTSHOT_ICON_PNG}" --out "${SWIFTSHOT_ICONSET_DIR}/icon_512x512@2x.png"
        COMMAND /usr/bin/iconutil -c icns "${SWIFTSHOT_ICONSET_DIR}" -o "${SWIFTSHOT_ICNS}"
        DEPENDS "${SWIFTSHOT_ICON_PNG}"
        VERBATIM
    )

    configure_file(
        "${CMAKE_SOURCE_DIR}/src/macos/Info.plist.in"
        "${SWIFTSHOT_GENERATED_DIR}/Info.plist"
        @ONLY
    )

    set_source_files_properties("${SWIFTSHOT_ICNS}" PROPERTIES
        GENERATED TRUE
        MACOSX_PACKAGE_LOCATION "Resources"
    )
    set_source_files_properties("${SWIFTSHOT_ICON_PNG}" PROPERTIES
        MACOSX_PACKAGE_LOCATION "Resources"
    )

    add_executable(SwiftShot MACOSX_BUNDLE
        src/macos/main.mm
        src/macos/AppDelegate.mm
        src/macos/GlobalHotkeyMac.mm
        src/macos/LoginItemMac.mm
        src/macos/ScreenCaptureMac.mm
        src/macos/ImageExportMac.mm
        src/macos/OverlayWindowMac.mm
        src/macos/SettingsWindowMac.mm
        src/macos/UpdateServiceMac.mm
        "${SWIFTSHOT_ICNS}"
        "${SWIFTSHOT_ICON_PNG}"
    )
    set_target_properties(SwiftShot PROPERTIES
        MACOSX_BUNDLE_INFO_PLIST "${SWIFTSHOT_GENERATED_DIR}/Info.plist"
        OUTPUT_NAME "SwiftShot"
        XCODE_ATTRIBUTE_CLANG_ENABLE_OBJC_ARC "YES"
    )
    target_compile_options(SwiftShot PRIVATE
        -Wall
        -Wextra
        $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>
    )
    target_link_libraries(SwiftShot PRIVATE
        swiftshot_core
        "-framework AppKit"
        "-framework Foundation"
        "-framework CoreFoundation"
        "-framework CoreGraphics"
        "-framework CoreText"
        "-framework CoreVideo"
        "-framework ScreenCaptureKit"
        "-framework Carbon"
        "-framework ImageIO"
        "-framework UniformTypeIdentifiers"
        "-framework UserNotifications"
        "-framework Security"
    )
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
if(APPLE)
    target_compile_options(swiftshot_tests PRIVATE -Wall -Wextra)
endif()

add_test(NAME swiftshot_tests COMMAND swiftshot_tests)
