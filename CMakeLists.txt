cmake_minimum_required(VERSION 3.24)
project(WinShunImageCompress VERSION 3.1.3 LANGUAGES C CXX RC)
if(NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Use Windows x64 MSVC Release")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:/utf-8>" "$<$<COMPILE_LANGUAGE:CXX>:/permissive->")
add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
add_link_options(/Brepro /INCREMENTAL:NO)
find_package(Qt6 6.12 REQUIRED COMPONENTS Core Gui Qml Quick)
find_package(ZXing CONFIG REQUIRED)
find_package(libavif CONFIG REQUIRED)
find_package(WebP CONFIG REQUIRED)
find_package(lcms2 CONFIG REQUIRED)
find_package(TIFF REQUIRED)
find_package(JPEG REQUIRED)
find_package(GIF REQUIRED)
find_package(ZLIB REQUIRED)
set(NATIVE_DEPS "" CACHE PATH "Prepared HEIF and imagequant directory from build-native.ps1")
set(iq "${NATIVE_DEPS}/imagequant")
add_library(imagequant STATIC "${iq}/libimagequant.c" "${iq}/blur.c" "${iq}/kmeans.c"
    "${iq}/mediancut.c" "${iq}/mempool.c" "${iq}/nearest.c" "${iq}/pam.c")
set_property(TARGET imagequant PROPERTY C_STANDARD 11)
target_include_directories(imagequant PUBLIC "${iq}")
add_library(heif SHARED IMPORTED)
set_target_properties(heif PROPERTIES IMPORTED_IMPLIB "${NATIVE_DEPS}/heif/lib/heif.lib"
    INTERFACE_INCLUDE_DIRECTORIES "${NATIVE_DEPS}/heif/include")

find_program(CARGO cargo REQUIRED)
set(svg_dir "${CMAKE_CURRENT_SOURCE_DIR}/native/svg")
set(svg_tool "${CMAKE_CURRENT_BINARY_DIR}/bin/svg-tool.exe")
add_custom_command(OUTPUT "${svg_tool}"
    COMMAND "${CMAKE_COMMAND}" -E env "RUSTFLAGS=-C target-feature=+crt-static"
        "${CARGO}" build --release --locked --manifest-path "${svg_dir}/Cargo.toml"
        --target-dir "${CMAKE_CURRENT_BINARY_DIR}/svg-build"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/bin"
    COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_BINARY_DIR}/svg-build/release/svg-tool.exe" "${svg_tool}"
    DEPENDS native/svg/Cargo.toml native/svg/Cargo.lock native/svg/src/main.rs VERBATIM)
add_custom_target(svg_tool_build DEPENDS "${svg_tool}")
install(PROGRAMS "${svg_tool}" DESTINATION bin)

add_library(compression STATIC native/compression.cpp native/codec_io.cpp native/containers.cpp
    native/tasks.cpp native/tasks.h native/quality.cpp)
set_target_properties(compression PROPERTIES AUTOMOC ON)
add_dependencies(compression svg_tool_build)
target_include_directories(compression PUBLIC native)
target_link_libraries(compression PUBLIC Qt6::Core Qt6::Gui ZXing::ZXing avif
    WebP::webp WebP::webpdemux WebP::libwebpmux TIFF::TIFF JPEG::JPEG GIF::GIF ZLIB::ZLIB lcms2::lcms2 heif imagequant)

add_library(ImageCompressApp SHARED native/main.cpp native/desktop_ui.cpp native/shell_menu.cpp native/settings_ui.cpp)
set_target_properties(ImageCompressApp PROPERTIES AUTOMOC ON)
target_link_libraries(ImageCompressApp PRIVATE compression Qt6::Qml Qt6::Quick shell32 advapi32 ole32 user32 dwmapi uuid)
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/icon.rc"
    "1 ICON \"${CMAKE_CURRENT_SOURCE_DIR}/assets/image-compress-v2.ico\"\n")
add_executable(WinShunImageCompress WIN32 native/bootstrap.cpp "${CMAKE_CURRENT_BINARY_DIR}/icon.rc")
set_property(TARGET WinShunImageCompress PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
target_link_libraries(WinShunImageCompress PRIVATE shell32 advapi32 version user32)
# Separate tiny launchers share the same application DLL and compression engine.
add_executable(ImageCompress WIN32 native/bootstrap.cpp "${CMAKE_CURRENT_BINARY_DIR}/icon.rc")
target_compile_definitions(ImageCompress PRIVATE IMAGECOMPRESS_PORTABLE)
set_property(TARGET ImageCompress PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded)
target_link_libraries(ImageCompress PRIVATE shell32 advapi32 version user32)
# The portable packager takes ImageCompress.exe from the build directory; the
# installed plugin stage deliberately keeps its exact original binary set.
install(TARGETS WinShunImageCompress ImageCompressApp RUNTIME DESTINATION .)
install(DIRECTORY "${NATIVE_DEPS}/heif/bin/" DESTINATION . FILES_MATCHING PATTERN "*.dll")

include(CTest)
if(BUILD_TESTING)
    add_executable(native_tests native/tests.cpp)
    target_link_libraries(native_tests PRIVATE compression)
    add_test(NAME native_tests COMMAND native_tests)
    add_executable(codec_tests native/codec_tests.cpp)
    target_link_libraries(codec_tests PRIVATE compression)
    add_test(NAME codec_tests COMMAND codec_tests)
    add_executable(runtime_tests native/runtime_tests.cpp)
    target_link_libraries(runtime_tests PRIVATE compression)
    add_test(NAME runtime_tests COMMAND runtime_tests)
    set_tests_properties(runtime_tests PROPERTIES TIMEOUT 30)
    add_executable(edition_tests native/edition_tests.cpp native/shell_menu.cpp)
    target_include_directories(edition_tests PRIVATE native)
    target_link_libraries(edition_tests PRIVATE Qt6::Core shell32 advapi32)
    add_test(NAME edition_tests COMMAND edition_tests)
    add_executable(settings_tests native/settings_tests.cpp native/settings_ui.cpp native/shell_menu.cpp native/desktop_ui.cpp)
    set_target_properties(settings_tests PROPERTIES AUTOMOC ON)
    target_include_directories(settings_tests PRIVATE native)
    target_link_libraries(settings_tests PRIVATE compression Qt6::Quick Qt6::Qml shell32 advapi32 user32 dwmapi ole32 uuid)
    add_test(NAME settings_tests COMMAND settings_tests)
    add_test(NAME settings_window_tests COMMAND settings_tests --window "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/settings-ui-check")
    # This test exercises HWND state; keep the other CI checks offscreen.
    set_tests_properties(settings_window_tests PROPERTIES TIMEOUT 20
        ENVIRONMENT "QT_QPA_PLATFORM=windows;QT_QUICK_BACKEND=software")
endif()
