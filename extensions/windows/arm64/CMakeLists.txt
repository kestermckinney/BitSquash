# Explorer on Arm PCs only loads an Arm64 menu and preview handler, even beside the x64 app.
# The main project builds these as an external project with the Arm64 compiler.
cmake_minimum_required(VERSION 3.25)

# The installer only carries the x64 C++ runtime, so everything here links it statically.
set(VCPKG_TARGET_TRIPLET arm64-windows-static CACHE STRING "")
set(CMAKE_POLICY_DEFAULT_CMP0091 NEW)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

project(BitSquashExplorerPreviewArm64 LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# The preview only lists and reads, so it needs no encryption, XML or regular expressions.
foreach(feature ENABLE_GNUTLS ENABLE_OPENSSL ENABLE_WINDOWS_CRYPTO ENABLE_LIBXML2 ENABLE_EXPAT ENABLE_ICONV)
    set(${feature} OFF)
endforeach()
set(POSIX_REGEX_LIB NONE CACHE STRING "" FORCE)
include(../../../cmake/ArchiveDependencies.cmake)

add_library(bitsquash-explorer SHARED ../ExplorerCommand.cpp ../ExplorerCommand.def)
target_compile_definitions(bitsquash-explorer PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(bitsquash-explorer PRIVATE /utf-8)
target_link_libraries(bitsquash-explorer PRIVATE ole32 shlwapi runtimeobject advapi32)
set_target_properties(bitsquash-explorer PROPERTIES OUTPUT_NAME "BitSquashExplorerArm64")

add_library(bitsquash-explorer-preview SHARED ../ArchivePreview.cpp ../PreviewArchive.cpp ../PreviewPdf.cpp ../PreviewSlide.cpp ../ArchivePreview.rc ../ExplorerCommand.def)
target_compile_definitions(bitsquash-explorer-preview PRIVATE UNICODE _UNICODE NOMINMAX ISOLATION_AWARE_ENABLED=1)
target_compile_options(bitsquash-explorer-preview PRIVATE /utf-8)
target_link_libraries(bitsquash-explorer-preview PRIVATE libzip::zip archive_static ole32 oleaut32 runtimeobject user32 gdi32 comctl32 shell32 shlwapi uxtheme advapi32 windowscodecs)
set_target_properties(bitsquash-explorer-preview PROPERTIES OUTPUT_NAME "BitSquashExplorerPreviewArm64")
