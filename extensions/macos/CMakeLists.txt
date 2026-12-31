function(add_bitsquash_extension name point principal frameworks attributes)
    set(target "BitSquash${name}")
    set(EXTENSION_POINT "${point}")
    set(EXTENSION_CLASS "${principal}")
    set(EXTENSION_ATTRIBUTES "${attributes}")
    configure_file(ExtensionInfo.plist.in "${CMAKE_CURRENT_BINARY_DIR}/${target}.plist.in" @ONLY)
    add_executable(${target} MACOSX_BUNDLE "${name}.mm" Preset.mm)
    set_target_properties(${target} PROPERTIES
        BUNDLE_EXTENSION appex
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_BINARY_DIR}/${target}.plist.in"
        MACOSX_BUNDLE_GUI_IDENTIFIER "org.bitsquash.BitSquash.${name}"
        MACOSX_BUNDLE_BUNDLE_NAME "BitSquash ${name}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
    )
    target_compile_options(${target} PRIVATE -fobjc-arc -fapplication-extension)
    target_link_options(${target} PRIVATE "LINKER:-e,_NSExtensionMain")
    target_link_libraries(${target} PRIVATE "-framework Foundation" "-framework AppKit" ${frameworks})
    add_dependencies(BitSquash ${target})
    set_property(GLOBAL APPEND PROPERTY BITSQUASH_EXTENSIONS ${target})
endfunction()

add_bitsquash_extension(QuickLook "com.apple.quicklook.preview" "BSQuickLook"
    "-framework QuickLookUI;-framework UniformTypeIdentifiers"
    [=[<key>QLIsDataBasedPreview</key><false/>
       <key>QLSupportsSearchableItems</key><false/>
       <key>QLSupportedContentTypes</key><array>
         <string>public.zip-archive</string><string>public.tar-archive</string>
         <string>org.7-zip.7-zip-archive</string><string>com.rarlab.rar-archive</string>
         <string>org.gnu.gnu-zip-archive</string><string>public.cpio-archive</string>
       </array>]=])
# Quick Look is sandboxed and cannot run the helper; it reads archives in its own process.
target_link_libraries(BitSquashQuickLook PRIVATE bitsquash-preview-core)
add_bitsquash_extension(Finder "com.apple.FinderSync" "BSFinder" "-framework FinderSync" "")
add_bitsquash_extension(Share "com.apple.share-services" "BSShare" "-framework UniformTypeIdentifiers"
    [=[<key>NSExtensionActivationRule</key><dict>
       <key>NSExtensionActivationSupportsFileWithMaxCount</key><integer>50</integer>
       </dict>]=])

execute_process(COMMAND /usr/bin/xcrun --find appintentsmetadataprocessor
    RESULT_VARIABLE shortcuts_available OUTPUT_QUIET ERROR_QUIET)
if(NOT shortcuts_available EQUAL 0)
    return()
endif()
set(shortcuts_source "${CMAKE_CURRENT_SOURCE_DIR}/Shortcuts.swift")
set(shortcuts_bundle "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/BitSquashShortcuts.appex")
set(shortcuts_binary "${shortcuts_bundle}/Contents/MacOS/BitSquashShortcuts")
set(shortcuts_build "${CMAKE_CURRENT_BINARY_DIR}/Shortcuts")
file(MAKE_DIRECTORY "${shortcuts_build}")
file(WRITE "${shortcuts_build}/sources.txt" "${shortcuts_source}\n")
file(WRITE "${shortcuts_build}/constants.txt" "${shortcuts_build}/shortcuts.constvalues\n")
file(WRITE "${shortcuts_build}/protocols.json"
    "[\"AppIntent\",\"AppShortcutsProvider\",\"AppEntity\",\"AppEnum\",\"DynamicOptionsProvider\"]")
configure_file(ShortcutsInfo.plist.in "${shortcuts_build}/Info.plist" @ONLY)
execute_process(COMMAND /usr/bin/xcrun --sdk macosx --show-sdk-path
    OUTPUT_VARIABLE shortcuts_sdk OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND /usr/bin/xcrun --find swiftc
    OUTPUT_VARIABLE swift_tool OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND /usr/bin/xcodebuild -version
    OUTPUT_VARIABLE xcode_version OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCH "Build version ([a-zA-Z0-9]+)" xcode_build "${xcode_version}")
set(xcode_build "${CMAKE_MATCH_1}")
get_filename_component(toolchain "${swift_tool}/../../.." ABSOLUTE)
set(shortcuts_archs ${CMAKE_OSX_ARCHITECTURES})
if(NOT shortcuts_archs)
    set(shortcuts_archs ${CMAKE_SYSTEM_PROCESSOR})
endif()
# The compiler builds one processor type at a time. The metadata is the same for all of them.
set(shortcuts_compile "")
set(shortcuts_slices "")
# Xcode 16 only knows the option as -const-gather-protocols-file. Later versions accept that name too.
foreach(arch IN LISTS shortcuts_archs)
    set(shortcuts_triple "${arch}-apple-macosx15.0")
    set(slice "${shortcuts_build}/BitSquashShortcuts-${arch}")
    list(APPEND shortcuts_slices "${slice}")
    list(APPEND shortcuts_compile COMMAND "${swift_tool}" -whole-module-optimization -parse-as-library
        -application-extension -sdk "${shortcuts_sdk}" -target "${shortcuts_triple}" -module-name BitSquashShortcuts
        "${shortcuts_source}" -emit-const-values-path "${shortcuts_build}/shortcuts.constvalues"
        -Xfrontend -const-gather-protocols-file -Xfrontend "${shortcuts_build}/protocols.json" -o "${slice}")
endforeach()
add_custom_command(OUTPUT "${shortcuts_binary}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${shortcuts_bundle}/Contents/MacOS" "${shortcuts_bundle}/Contents/Resources"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${shortcuts_build}/Info.plist" "${shortcuts_bundle}/Contents/Info.plist"
    ${shortcuts_compile}
    COMMAND /usr/bin/lipo -create ${shortcuts_slices} -output "${shortcuts_binary}"
    COMMAND /usr/bin/xcrun appintentsmetadataprocessor --output "${shortcuts_bundle}/Contents/Resources"
        --toolchain-dir "${toolchain}" --module-name BitSquashShortcuts --sdk-root "${shortcuts_sdk}"
        --xcode-version "${xcode_build}" --platform-family macOS --deployment-target 15.0
        --target-triple "${shortcuts_triple}" --source-file-list "${shortcuts_build}/sources.txt"
        --swift-const-vals-list "${shortcuts_build}/constants.txt"
    COMMAND /usr/bin/codesign --force --sign "${BITSQUASH_CODESIGN_IDENTITY}"
        --entitlements "${CMAKE_CURRENT_SOURCE_DIR}/Sandbox.entitlements" "${shortcuts_bundle}"
    DEPENDS "${shortcuts_source}" "${shortcuts_build}/Info.plist" Sandbox.entitlements
    VERBATIM
)
add_custom_target(bitsquash-shortcuts DEPENDS "${shortcuts_binary}")
set_property(GLOBAL PROPERTY BITSQUASH_SHORTCUTS_BUNDLE "${shortcuts_bundle}")
