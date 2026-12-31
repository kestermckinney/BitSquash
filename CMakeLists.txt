cmake_minimum_required(VERSION 3.25)

project(BitSquash VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Release builds set CMAKE_OSX_DEPLOYMENT_TARGET. See packaging/macos/build_installer.sh.
set(BITSQUASH_MIN_MACOS "13.0")
if(CMAKE_OSX_DEPLOYMENT_TARGET)
    set(BITSQUASH_MIN_MACOS "${CMAKE_OSX_DEPLOYMENT_TARGET}")
endif()

if(NOT APPLE AND NOT WIN32 AND NOT UNIX)
    message(WARNING "BitSquash is currently developed for macOS and Windows; this platform is untested.")
endif()

set(bitsquash_qt_components Widgets Concurrent Test WebEngineWidgets WebChannel Pdf Network)
if(UNIX AND NOT APPLE)
    list(APPEND bitsquash_qt_components DBus)
endif()
find_package(Qt6 6.4 REQUIRED COMPONENTS ${bitsquash_qt_components})
if(UNIX AND NOT APPLE)
    find_package(OpenSSL REQUIRED)
    include(GNUInstallDirs)
endif()
block(SCOPE_FOR VARIABLES)
    include(cmake/ArchiveDependencies.cmake)
endblock()

if(MSVC)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:/utf-8> $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# Engine: pure C++20 + libzip, no Qt types.
# ---------------------------------------------------------------------------
add_library(bitsquash-engine STATIC
    src/engine/ArchiveReader.cpp
    src/engine/ArchiveVolumes.cpp
    src/engine/BrotliStream.cpp
    src/engine/ArchiveEntry.cpp
    src/engine/ExtractionWriter.cpp
    src/engine/ZipArchive.cpp
)
target_include_directories(bitsquash-engine PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(bitsquash-engine PUBLIC libzip::zip PRIVATE archive_static brotlidec brotlienc)
if(APPLE)
    target_link_libraries(bitsquash-engine PRIVATE "-framework CoreFoundation")
endif()

# ---------------------------------------------------------------------------
# Core services (Qt Core only): settings, background jobs.
# ---------------------------------------------------------------------------
include(cmake/SevenZip.cmake)
add_library(bitsquash-core STATIC
    src/core/ArchiveAccess.cpp
    src/core/ArchiveLayout.cpp
    src/core/ArchiveNames.cpp
    src/core/PresetRules.cpp
    src/core/KdeIntegration.cpp
    src/core/AppLink.cpp
    src/core/EditableArchive.cpp
    src/core/ArchiveJob.cpp
)
target_include_directories(bitsquash-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(bitsquash-core PUBLIC bitsquash-engine Qt6::Core Qt6::Concurrent)
if(NOT WIN32)
    find_package(Iconv REQUIRED)
    target_link_libraries(bitsquash-core PRIVATE Iconv::Iconv)
endif()


# ---------------------------------------------------------------------------
# UI library (Qt Widgets).
# ---------------------------------------------------------------------------
add_library(bitsquash-ui STATIC
    src/ui/MainWindow.cpp
    src/ui/ArchiveMenus.cpp
    src/ui/ArchiveFilters.cpp
    src/ui/AppSetup.cpp
    src/ui/ChecksumsDialog.cpp
    src/ui/CompletionAction.cpp
    src/ui/ExtractDialog.cpp
    src/ui/Favorites.cpp
    src/ui/FileRules.cpp
    src/ui/HelpLine.cpp
    src/ui/HelpWindow.cpp
    src/ui/MoreOptions.cpp
    src/ui/OperationsQueue.cpp
    src/ui/SaveDialog.cpp
    src/ui/Slideshow.cpp
    src/ui/Theme.cpp
    src/ui/Transcript.cpp
    src/ui/TrayIcon.cpp
    src/ui/Updates.cpp
    src/ui/Passwords.cpp
    src/ui/ArchiveScreen.cpp
    src/ui/LivePreview.cpp
    src/ui/ArchiveScreen.h
    src/ui/PreferencesDialog.cpp
    src/ui/PreferencesDialog.h
)
if(APPLE)
    enable_language(OBJCXX)
    target_sources(bitsquash-ui PRIVATE src/platform/DesktopServicesMac.mm src/platform/PasswordVaultMac.mm src/platform/AppleScriptMac.mm)
    target_compile_options(bitsquash-ui PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
    target_link_libraries(bitsquash-ui PRIVATE "-framework AppKit" "-framework Security" "-framework UniformTypeIdentifiers" "-framework CoreSpotlight")
    set_source_files_properties(src/platform/PasswordVaultMac.mm PROPERTIES COMPILE_OPTIONS "-Wno-deprecated-declarations")
elseif(WIN32)
    target_sources(bitsquash-ui PRIVATE src/platform/DesktopServices.cpp src/platform/PasswordVaultWindows.cpp)
    target_link_libraries(bitsquash-ui PRIVATE crypt32 ole32 shell32)
elseif(UNIX)
    target_sources(bitsquash-ui PRIVATE
        src/platform/DesktopServicesLinux.cpp
        src/platform/PasswordVaultLinux.cpp
        src/platform/LinuxIntegration.cpp
    )
    target_link_libraries(bitsquash-ui PRIVATE Qt6::DBus OpenSSL::Crypto)
else()
    target_sources(bitsquash-ui PRIVATE src/platform/DesktopServices.cpp src/platform/PasswordVault.cpp)
endif()
set(BITSQUASH_RELEASE_FEED "" CACHE STRING "HTTPS release feed for update notices")
if(BITSQUASH_RELEASE_FEED)
    if(NOT BITSQUASH_RELEASE_FEED MATCHES "^https://")
        message(FATAL_ERROR "BITSQUASH_RELEASE_FEED must be an HTTPS URL")
    endif()
    target_compile_definitions(bitsquash-ui PRIVATE BITSQUASH_RELEASE_FEED="${BITSQUASH_RELEASE_FEED}")
endif()
target_include_directories(bitsquash-ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(bitsquash-ui PUBLIC bitsquash-core Qt6::Widgets Qt6::WebEngineWidgets Qt6::WebChannel Qt6::Pdf Qt6::Network)

# The help page and its pictures, for the app and its tests.
file(GLOB help_files RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} CONFIGURE_DEPENDS
    help/index.html help/Gabarito.woff2 help/images/*.png)

# ---------------------------------------------------------------------------
# GUI application (BitSquash.app on macOS).
# ---------------------------------------------------------------------------
add_executable(BitSquash MACOSX_BUNDLE
    src/app/main.cpp
)
if(WIN32)
    set_target_properties(BitSquash PROPERTIES WIN32_EXECUTABLE TRUE)
elseif(UNIX AND NOT APPLE)
    set_target_properties(BitSquash PROPERTIES OUTPUT_NAME "bitsquash-gui")
endif()
target_link_libraries(BitSquash PRIVATE bitsquash-ui bitsquash-core bitsquash-engine Qt6::Widgets)
target_compile_definitions(BitSquash PRIVATE BITSQUASH_VERSION="${PROJECT_VERSION}")
qt_add_resources(BitSquash bitsquash_assets
    PREFIX "/bitsquash"
    FILES src/ui/runtime.html assets/BitSquash.png ${help_files}
)
if(APPLE)
    target_sources(BitSquash PRIVATE assets/BitSquash.icns src/app/BitSquash.sdef)
    set_source_files_properties(assets/BitSquash.icns src/app/BitSquash.sdef PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
endif()
set_target_properties(BitSquash PROPERTIES
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/src/app/Info.plist.in"
    MACOSX_BUNDLE_ICON_FILE "BitSquash.icns"
    MACOSX_BUNDLE_BUNDLE_NAME "BitSquash"
    MACOSX_BUNDLE_BUNDLE_VERSION ${PROJECT_VERSION}
    MACOSX_BUNDLE_SHORT_VERSION_STRING ${PROJECT_VERSION}
    MACOSX_BUNDLE_GUI_IDENTIFIER "org.bitsquash.BitSquash"
    MACOSX_BUNDLE_COPYRIGHT "GPL-3.0-or-later"
)

# ---------------------------------------------------------------------------
# CLI and shared preset settings.
# ---------------------------------------------------------------------------
add_executable(bitsquash-cli src/cli/main.cpp)
if(WIN32)
    set_target_properties(bitsquash-cli PROPERTIES OUTPUT_NAME "bitsquash-cli")
else()
    set_target_properties(bitsquash-cli PROPERTIES OUTPUT_NAME "bitsquash")
endif()
if(UNIX AND NOT APPLE)
    add_dependencies(BitSquash bitsquash-cli)
endif()
target_link_libraries(bitsquash-cli PRIVATE bitsquash-core Qt6::Core)
target_compile_definitions(bitsquash-cli PRIVATE BITSQUASH_VERSION="${PROJECT_VERSION}")
if(APPLE)
    add_dependencies(BitSquash bitsquash-cli)
    add_custom_command(TARGET BitSquash POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/Helpers
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:bitsquash-cli>
            $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/Helpers/bitsquash
    )
endif()

if(APPLE)
    add_library(bitsquash-preview-core STATIC src/preview/PreviewArchive.cpp)
    target_include_directories(bitsquash-preview-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(bitsquash-preview-core PUBLIC bitsquash-engine)
    add_executable(bitsquash-preview src/preview/main.cpp)
    target_link_libraries(bitsquash-preview PRIVATE bitsquash-preview-core)
    add_dependencies(BitSquash bitsquash-preview)
    set(BITSQUASH_CODESIGN_IDENTITY "-" CACHE STRING "macOS code signing identity for BitSquash and its extensions")
    add_subdirectory(extensions/macos)
    get_property(shortcuts_bundle GLOBAL PROPERTY BITSQUASH_SHORTCUTS_BUNDLE)
    get_property(bitsquash_extensions GLOBAL PROPERTY BITSQUASH_EXTENSIONS)
    add_custom_target(bitsquash-app-extensions ALL
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/PlugIns
        COMMAND ${CMAKE_COMMAND} -E make_directory $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/Helpers
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:bitsquash-cli>
            $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/Helpers/bitsquash
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:bitsquash-preview>
            $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/Helpers/bitsquash-preview
        COMMAND /usr/bin/codesign --force --sign "${BITSQUASH_CODESIGN_IDENTITY}"
            $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/Helpers/bitsquash
        COMMAND /usr/bin/codesign --force --sign "${BITSQUASH_CODESIGN_IDENTITY}"
            $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/Helpers/bitsquash-preview
        DEPENDS BitSquash bitsquash-preview ${bitsquash_extensions}
    )
    set(licenses "$<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/Resources/Licenses")
    set(license_files LICENSE BitSquash.txt THIRD_PARTY_NOTICES.md THIRD_PARTY_NOTICES.md
        third_party/libzip/LICENSE libzip.txt third_party/libarchive/COPYING libarchive.txt
        third_party/brotli/LICENSE Brotli.txt third_party/xz/COPYING XZ.txt third_party/zstd/LICENSE Zstandard.txt)
    add_custom_command(TARGET bitsquash-app-extensions POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "${licenses}")
    while(license_files)
        list(POP_FRONT license_files source target)
        add_custom_command(TARGET bitsquash-app-extensions POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_CURRENT_SOURCE_DIR}/${source}" "${licenses}/${target}")
    endwhile()
    foreach(extension IN LISTS bitsquash_extensions)
        add_custom_command(TARGET bitsquash-app-extensions POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory $<TARGET_BUNDLE_DIR:${extension}>
                $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/PlugIns/$<TARGET_BUNDLE_DIR_NAME:${extension}>
            COMMAND /usr/bin/codesign --force --sign "${BITSQUASH_CODESIGN_IDENTITY}"
                --entitlements "${CMAKE_CURRENT_SOURCE_DIR}/extensions/macos/Sandbox.entitlements"
                $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/PlugIns/$<TARGET_BUNDLE_DIR_NAME:${extension}>
        )
    endforeach()
    if(TARGET bitsquash-shortcuts)
        add_dependencies(bitsquash-app-extensions bitsquash-shortcuts)
        add_custom_command(TARGET bitsquash-app-extensions POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_directory "${shortcuts_bundle}"
                $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/PlugIns/BitSquashShortcuts.appex
        )
    endif()
    if(BITSQUASH_7ZZ_EXECUTABLE)
        add_custom_command(TARGET bitsquash-app-extensions POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BITSQUASH_7ZZ_EXECUTABLE}"
                $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/Helpers/7zz
            COMMAND /usr/bin/codesign --force --sign "${BITSQUASH_CODESIGN_IDENTITY}"
                $<TARGET_BUNDLE_CONTENT_DIR:BitSquash>/Helpers/7zz
        )
        get_filename_component(sevenzip_location "${BITSQUASH_7ZZ_EXECUTABLE}" DIRECTORY)
        if(EXISTS "${sevenzip_location}/License.txt")
            add_custom_command(TARGET bitsquash-app-extensions POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different "${sevenzip_location}/License.txt"
                    "${licenses}/7-Zip.txt"
            )
        endif()
        add_custom_command(TARGET bitsquash-cli POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BITSQUASH_7ZZ_EXECUTABLE}" $<TARGET_FILE_DIR:bitsquash-cli>/7zz
        )
    endif()
    add_custom_command(TARGET bitsquash-app-extensions POST_BUILD
        COMMAND /usr/bin/codesign --force --sign "${BITSQUASH_CODESIGN_IDENTITY}" $<TARGET_BUNDLE_DIR:BitSquash>
    )
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
enable_testing()
add_executable(bitsquash-engine-tests tests/engine_tests.cpp)
target_link_libraries(bitsquash-engine-tests PRIVATE bitsquash-engine Qt6::Test)
add_test(NAME engine-tests COMMAND bitsquash-engine-tests)
if(APPLE)
    set_tests_properties(engine-tests PROPERTIES ENVIRONMENT "BITSQUASH_SKIP_DISK_IMAGES=1")
    add_test(NAME disk-image-round-trip COMMAND bitsquash-engine-tests linksAndPermissionsRoundTrip:dmg)
    add_test(NAME disk-image-cancel COMMAND bitsquash-engine-tests cancelAndProgress:dmg)
    add_test(NAME disk-image-damage COMMAND bitsquash-engine-tests testsDiskImages)
endif()

add_executable(bitsquash-cli-tests tests/cli_tests.cpp)
target_link_libraries(bitsquash-cli-tests PRIVATE bitsquash-core Qt6::Test)
add_dependencies(bitsquash-cli-tests bitsquash-cli)
if(APPLE)
    add_dependencies(bitsquash-cli-tests bitsquash-preview)
endif()
add_test(NAME cli-tests COMMAND bitsquash-cli-tests)

if(APPLE)
    # The extensions look for the helper inside the app that contains them.
    set(extension_test_app "${CMAKE_BINARY_DIR}/tests/ExtensionTests.app/Contents")
    add_executable(bitsquash-extension-tests tests/extension_tests.mm extensions/macos/Preset.mm)
    set_target_properties(bitsquash-extension-tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${extension_test_app}/Helpers")
    target_compile_options(bitsquash-extension-tests PRIVATE -fobjc-arc)
    target_compile_definitions(bitsquash-extension-tests PRIVATE BITSQUASH_SETTINGS_DOMAIN="org.bitsquash.ExtensionTests")
    target_link_libraries(bitsquash-extension-tests PRIVATE bitsquash-preview-core "-framework AppKit" "-framework FinderSync"
        "-framework QuickLookUI" "-framework UniformTypeIdentifiers")
    add_dependencies(bitsquash-extension-tests bitsquash-preview)
    add_custom_command(TARGET bitsquash-extension-tests POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_FILE:bitsquash-preview> "${extension_test_app}/Helpers/")
    add_test(NAME extension-tests COMMAND bitsquash-extension-tests)
endif()

if(UNIX AND NOT APPLE)
    add_executable(bitsquash-linux-tests tests/linux_tests.cpp)
    target_link_libraries(bitsquash-linux-tests PRIVATE bitsquash-ui Qt6::Test)
    add_test(NAME linux-tests COMMAND bitsquash-linux-tests)
    set_tests_properties(linux-tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    find_program(BITSQUASH_PYTHON3 python3)
    if(BITSQUASH_PYTHON3)
        add_test(NAME nautilus-extension-tests
            COMMAND ${BITSQUASH_PYTHON3} ${CMAKE_CURRENT_SOURCE_DIR}/tests/nautilus_extension_test.py)
    endif()
    find_program(BITSQUASH_GJS gjs)
    if(BITSQUASH_GJS AND EXISTS "/usr/share/sushi/org.gnome.NautilusPreviewer.src.gresource")
        add_test(NAME sushi-plugin-test
            COMMAND ${BITSQUASH_GJS} -m ${CMAKE_CURRENT_SOURCE_DIR}/tests/sushi_plugin_test.mjs
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(sushi-plugin-test PROPERTIES
            ENVIRONMENT "PATH=${CMAKE_CURRENT_BINARY_DIR}/bin:$ENV{PATH}")
    endif()
endif()

add_executable(bitsquash-ui-tests tests/ui_tests.cpp)
target_link_libraries(bitsquash-ui-tests PRIVATE bitsquash-ui archive_static Qt6::Test)
if(APPLE)
    target_link_libraries(bitsquash-ui-tests PRIVATE "-framework CoreFoundation")
endif()
qt_add_resources(bitsquash-ui-tests bitsquash_test_assets
    PREFIX "/bitsquash"
    FILES src/ui/runtime.html ${help_files}
)
add_test(NAME ui-tests COMMAND bitsquash-ui-tests)
set_tests_properties(ui-tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu")

# ---------------------------------------------------------------------------
# Linux / GNOME installation
# ---------------------------------------------------------------------------
if(UNIX AND NOT APPLE)
    set(BITSQUASH_GUI "${CMAKE_INSTALL_FULL_BINDIR}/bitsquash-gui")
    configure_file(packaging/linux/org.bitsquash.BitSquash.desktop.in
        "${CMAKE_CURRENT_BINARY_DIR}/org.bitsquash.BitSquash.desktop" @ONLY)
    configure_file(packaging/linux/org.bitsquash.BitSquash.service.in
        "${CMAKE_CURRENT_BINARY_DIR}/org.bitsquash.BitSquash.service" @ONLY)
    install(TARGETS BitSquash bitsquash-cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/org.bitsquash.BitSquash.desktop"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES
        "${CMAKE_CURRENT_BINARY_DIR}/org.bitsquash.BitSquash.service"
        DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/services)
    install(FILES
        packaging/linux/org.bitsquash.BitSquash.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
    install(FILES assets/BitSquash.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
        RENAME org.bitsquash.BitSquash.svg)
    install(FILES assets/BitSquash.png
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps
        RENAME org.bitsquash.BitSquash.png)
    install(FILES extensions/nautilus/bitsquash-nautilus.py
        DESTINATION ${CMAKE_INSTALL_DATADIR}/nautilus-python/extensions)
    # Sushi 51 hard-codes its system plugin directory as <prefix>/lib/sushi/plugins-1.
    install(FILES extensions/sushi/bitsquash-sushi.js
        DESTINATION lib/sushi/plugins-1)
    install(FILES LICENSE THIRD_PARTY_NOTICES.md
        DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/bitsquash)
    install(FILES packaging/linux/kde-integration
        DESTINATION ${CMAKE_INSTALL_DATADIR}/bitsquash)
    if(BITSQUASH_7ZZ_EXECUTABLE)
        install(PROGRAMS "${BITSQUASH_7ZZ_EXECUTABLE}"
            DESTINATION ${CMAKE_INSTALL_LIBEXECDIR}/bitsquash)
    endif()
endif()

# ---------------------------------------------------------------------------
# Makes the pictures in help/images from the real windows. Run it by hand:
# cmake --build build/debug --target help-pictures
# ---------------------------------------------------------------------------
if((APPLE OR WIN32) AND Qt6_VERSION VERSION_GREATER_EQUAL 6.8)
    add_executable(bitsquash-help-pictures EXCLUDE_FROM_ALL tools/help_pictures.cpp)
    target_link_libraries(bitsquash-help-pictures PRIVATE bitsquash-ui)
    if(APPLE)
        target_link_libraries(bitsquash-help-pictures PRIVATE bitsquash-preview-core)
        target_sources(bitsquash-help-pictures PRIVATE tools/help_quick_look.mm extensions/macos/Preset.mm)
        target_compile_options(bitsquash-help-pictures PRIVATE $<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>)
        target_compile_definitions(bitsquash-help-pictures PRIVATE BITSQUASH_SETTINGS_DOMAIN="org.bitsquash.HelpPictures")
        target_link_libraries(bitsquash-help-pictures PRIVATE
            "-framework AppKit" "-framework QuickLookUI" "-framework UniformTypeIdentifiers")
    endif()
    qt_add_resources(bitsquash-help-pictures bitsquash_help_runtime_assets PREFIX "/bitsquash" FILES src/ui/runtime.html)
    add_custom_target(help-pictures
        COMMAND bitsquash-help-pictures "${CMAKE_CURRENT_SOURCE_DIR}/help/images"
        USES_TERMINAL)
endif()
if(WIN32)
    enable_language(RC)
    configure_file(src/app/BitSquash.rc.in "${CMAKE_CURRENT_BINARY_DIR}/BitSquash.rc" @ONLY)
    target_sources(BitSquash PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/BitSquash.rc")
    target_sources(bitsquash-cli PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/BitSquash.rc")
    add_subdirectory(extensions/windows)
    add_executable(bitsquash-windows-tests tests/windows_tests.cpp)
    target_link_libraries(bitsquash-windows-tests PRIVATE bitsquash-ui Qt6::Test ole32 shell32 shlwapi advapi32 user32)
    target_compile_definitions(bitsquash-windows-tests PRIVATE
        BITSQUASH_EXPLORER_DLL="$<TARGET_FILE:bitsquash-explorer>"
        BITSQUASH_PREVIEW_DLL="$<TARGET_FILE:bitsquash-explorer-preview>")
    add_dependencies(bitsquash-windows-tests bitsquash-explorer bitsquash-explorer-preview)
    add_test(NAME windows-tests COMMAND bitsquash-windows-tests)
    # The offscreen platform of the other UI tests has no light and dark colors.
    add_test(NAME ui-colors COMMAND bitsquash-ui-tests colorsFollowTheSystem)
    set_tests_properties(ui-colors PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=windows;QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu")
    set_tests_properties(windows-tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/installer-version.nsh"
        "!define BITSQUASH_VERSION \"${PROJECT_VERSION}\"\n")
    get_target_property(bitsquash_qmake Qt6::qmake IMPORTED_LOCATION)
    get_filename_component(bitsquash_qt_bin "${bitsquash_qmake}" DIRECTORY)
    set_tests_properties(engine-tests cli-tests ui-tests windows-tests ui-colors PROPERTIES
        # Without a console, Qt sends test results to the debugger and the log stays empty.
        ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${bitsquash_qt_bin};QT_FORCE_STDERR_LOGGING=set:1")
    find_program(BITSQUASH_WINDEPLOYQT windeployqt HINTS "${bitsquash_qt_bin}" REQUIRED)
    set(bitsquash_deploy_dir "${CMAKE_CURRENT_BINARY_DIR}/deploy/$<CONFIG>")
    get_filename_component(bitsquash_msvc_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    file(GLOB bitsquash_crt_dirs
        "${bitsquash_msvc_bin}/../../../../../../Redist/MSVC/*/x64/Microsoft.VC*.CRT")
    list(SORT bitsquash_crt_dirs COMPARE NATURAL ORDER DESCENDING)
    if(bitsquash_crt_dirs)
        list(GET bitsquash_crt_dirs 0 bitsquash_crt_dir)
        file(GLOB bitsquash_crt_files "${bitsquash_crt_dir}/*.dll")
    endif()
    set(bitsquash_windows_helper_commands)
    if(BITSQUASH_7ZZ_EXECUTABLE)
        get_filename_component(bitsquash_sevenzip_dir "${BITSQUASH_7ZZ_EXECUTABLE}" DIRECTORY)
        list(APPEND bitsquash_windows_helper_commands
            COMMAND ${CMAKE_COMMAND} -E copy "${BITSQUASH_7ZZ_EXECUTABLE}" "${bitsquash_deploy_dir}/7z.exe")
        add_custom_command(TARGET bitsquash-cli POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BITSQUASH_7ZZ_EXECUTABLE}" "$<TARGET_FILE_DIR:bitsquash-cli>/7z.exe")
        add_dependencies(BitSquash bitsquash-cli)
        foreach(helper_file 7z.dll License.txt)
            if(EXISTS "${bitsquash_sevenzip_dir}/${helper_file}")
                add_custom_command(TARGET bitsquash-cli POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${bitsquash_sevenzip_dir}/${helper_file}" "$<TARGET_FILE_DIR:bitsquash-cli>")
                list(APPEND bitsquash_windows_helper_commands
                    COMMAND ${CMAKE_COMMAND} -E copy "${bitsquash_sevenzip_dir}/${helper_file}" "${bitsquash_deploy_dir}")
            endif()
        endforeach()
    endif()
    set(BITSQUASH_WINDOWS_PUBLISHER "" CACHE STRING "Subject of the Windows package signing certificate")
    if(BITSQUASH_WINDOWS_PUBLISHER)
        configure_file(extensions/windows/AppxManifest.xml.in
            "${CMAKE_CURRENT_BINARY_DIR}/explorer-package/AppxManifest.xml" @ONLY)
        set(bitsquash_identity_element
            "<msix xmlns=\"urn:schemas-microsoft-com:msix.v1\" publisher=\"${BITSQUASH_WINDOWS_PUBLISHER}\" packageName=\"BitSquash.Explorer\" applicationId=\"BitSquash\"/>")
    endif()
    configure_file(extensions/windows/BitSquash.manifest.in
        "${CMAKE_CURRENT_BINARY_DIR}/BitSquash.manifest" @ONLY)
    target_sources(BitSquash PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/BitSquash.manifest")
    unset(bitsquash_identity_element)
    configure_file(extensions/windows/BitSquash.manifest.in
        "${CMAKE_CURRENT_BINARY_DIR}/bitsquash-cli.manifest" @ONLY)
    target_sources(bitsquash-cli PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/bitsquash-cli.manifest")
    if(BITSQUASH_WINDOWS_PUBLISHER)
        configure_file(assets/BitSquash.png "${CMAKE_CURRENT_BINARY_DIR}/explorer-package/BitSquash.png" COPYONLY)
    endif()
    set(bitsquash_deploy_licenses "${bitsquash_deploy_dir}/Licenses")
    set(bitsquash_license_sources LICENSE BitSquash.txt THIRD_PARTY_NOTICES.md THIRD_PARTY_NOTICES.md
        third_party/libzip/LICENSE libzip.txt third_party/libarchive/COPYING libarchive.txt
        third_party/brotli/LICENSE Brotli.txt third_party/xz/COPYING XZ.txt third_party/zstd/LICENSE Zstandard.txt)
    set(bitsquash_license_commands)
    while(bitsquash_license_sources)
        list(POP_FRONT bitsquash_license_sources source name)
        list(APPEND bitsquash_license_commands
            COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/${source}" "${bitsquash_deploy_licenses}/${name}")
    endwhile()
    foreach(dependency bzip2 libxml2 zlib)
        set(source "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/${dependency}/copyright")
        if(EXISTS "${source}")
            list(APPEND bitsquash_license_commands
                COMMAND ${CMAKE_COMMAND} -E copy "${source}" "${bitsquash_deploy_licenses}/${dependency}.txt")
        endif()
    endforeach()
    set(bitsquash_arm64_preview_command)
    set(bitsquash_arm64_preview_target)
    if(BITSQUASH_ARM64_PREVIEW)
        set(bitsquash_arm64_preview_command
            COMMAND ${CMAKE_COMMAND} -E copy ${BITSQUASH_ARM64_FILES} "${bitsquash_deploy_dir}")
        set(bitsquash_arm64_preview_target bitsquash-explorer-preview-arm64)
    endif()
    add_custom_target(deploy
        COMMAND ${CMAKE_COMMAND} -E make_directory "${bitsquash_deploy_dir}"
        COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:BitSquash>" "$<TARGET_FILE:bitsquash-cli>" "$<TARGET_FILE:bitsquash-explorer>" "$<TARGET_FILE:bitsquash-explorer-preview>"
            "${bitsquash_deploy_dir}"
        COMMAND ${CMAKE_COMMAND} -E copy "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/ExplorerPackage.ps1"
            "${bitsquash_deploy_dir}"
        COMMAND "${BITSQUASH_WINDEPLOYQT}" --no-compiler-runtime
            "${bitsquash_deploy_dir}/BitSquash.exe"
        COMMAND ${CMAKE_COMMAND} -E copy ${bitsquash_crt_files} "${bitsquash_deploy_dir}"
        COMMAND ${CMAKE_COMMAND} -E make_directory "${bitsquash_deploy_licenses}"
        ${bitsquash_license_commands}
        ${bitsquash_windows_helper_commands}
        ${bitsquash_arm64_preview_command}
        DEPENDS BitSquash bitsquash-cli bitsquash-explorer bitsquash-explorer-preview ${bitsquash_arm64_preview_target}
        VERBATIM)
endif()
