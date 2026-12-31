add_library(bitsquash-explorer SHARED ExplorerCommand.cpp ExplorerCommand.def)
target_compile_definitions(bitsquash-explorer PRIVATE UNICODE _UNICODE NOMINMAX)
target_compile_options(bitsquash-explorer PRIVATE /utf-8)
target_link_libraries(bitsquash-explorer PRIVATE ole32 shlwapi runtimeobject advapi32)
# File Explorer loads this one itself, where the C++ runtime of the app is out of reach.
set_target_properties(bitsquash-explorer PROPERTIES OUTPUT_NAME "BitSquashExplorer"
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

add_library(bitsquash-explorer-preview SHARED ArchivePreview.cpp PreviewArchive.cpp PreviewPdf.cpp PreviewSlide.cpp ArchivePreview.rc ExplorerCommand.def)
target_compile_definitions(bitsquash-explorer-preview PRIVATE UNICODE _UNICODE NOMINMAX ISOLATION_AWARE_ENABLED=1)
target_compile_options(bitsquash-explorer-preview PRIVATE /utf-8)
target_link_libraries(bitsquash-explorer-preview PRIVATE libzip::zip archive_static ole32 oleaut32 runtimeobject user32 gdi32 comctl32 shell32 shlwapi uxtheme advapi32 windowscodecs)
set_target_properties(bitsquash-explorer-preview PROPERTIES OUTPUT_NAME "BitSquashExplorerPreview")

option(BITSQUASH_ARM64_PREVIEW "Build the Explorer menu and archive preview for Arm PCs. Needs the Visual Studio ARM64 build tools." ON)
if(BITSQUASH_ARM64_PREVIEW)
    include(ExternalProject)
    set(bitsquash_arm64_generator "Visual Studio 17 2022")
    if(CMAKE_GENERATOR MATCHES "^Visual Studio")
        set(bitsquash_arm64_generator "${CMAKE_GENERATOR}")
    endif()
    set(bitsquash_arm64_dir "${CMAKE_CURRENT_BINARY_DIR}/arm64")
    if(CMAKE_TOOLCHAIN_FILE)
        set(bitsquash_arm64_toolchain CMAKE_ARGS "-DCMAKE_TOOLCHAIN_FILE=${CMAKE_TOOLCHAIN_FILE}")
    endif()
    ExternalProject_Add(bitsquash-explorer-preview-arm64
        SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/arm64"
        BINARY_DIR "${bitsquash_arm64_dir}"
        CMAKE_GENERATOR "${bitsquash_arm64_generator}"
        CMAKE_GENERATOR_PLATFORM ARM64
        ${bitsquash_arm64_toolchain}
        BUILD_COMMAND ${CMAKE_COMMAND} --build <BINARY_DIR> --config Release --target bitsquash-explorer bitsquash-explorer-preview
        BUILD_ALWAYS ON
        INSTALL_COMMAND "")
    set(BITSQUASH_ARM64_FILES "${bitsquash_arm64_dir}/Release/BitSquashExplorerArm64.dll"
        "${bitsquash_arm64_dir}/Release/BitSquashExplorerPreviewArm64.dll" PARENT_SCOPE)
endif()
