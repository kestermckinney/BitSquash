option(BITSQUASH_FETCH_7ZIP "Download the pinned 7-Zip console tool" OFF)
set(BITSQUASH_7ZZ_EXECUTABLE "" CACHE FILEPATH "Path to a 7-Zip 7zz executable to bundle")
if(APPLE AND BITSQUASH_FETCH_7ZIP AND NOT BITSQUASH_7ZZ_EXECUTABLE)
    # 7-Zip publishes one download for each processor type. A universal app needs both.
    set(sevenzip_archs ${CMAKE_OSX_ARCHITECTURES})
    if(NOT sevenzip_archs)
        set(sevenzip_archs ${CMAKE_SYSTEM_PROCESSOR})
    endif()
    set(sevenzip_file_arm64 7z2606-mac.tar.xz)
    set(sevenzip_sha_arm64 b6f17920b4240940461dac8ef4009891881ac44d2a5ead625ede2ec8472185dd)
    set(sevenzip_file_x86_64 7z2606-mac-x64.tar.xz)
    set(sevenzip_sha_x86_64 3af68b124052da7fc2a246c96b0bea6a68bfee389baa788f4cead1a133445586)
    set(sevenzip_root "${CMAKE_BINARY_DIR}/../dependencies/7zip-26.06")
    set(sevenzip_tools "")
    foreach(arch IN LISTS sevenzip_archs)
        if(NOT DEFINED sevenzip_file_${arch})
            message(FATAL_ERROR "There is no pinned 7-Zip download for ${arch}")
        endif()
        set(sevenzip_dir "${sevenzip_root}/${arch}")
        file(MAKE_DIRECTORY "${sevenzip_dir}")
        file(DOWNLOAD "https://github.com/ip7z/7zip/releases/download/26.06/${sevenzip_file_${arch}}"
            "${sevenzip_dir}/release.tar.xz" EXPECTED_HASH "SHA256=${sevenzip_sha_${arch}}" TLS_VERIFY ON TIMEOUT 60)
        file(ARCHIVE_EXTRACT INPUT "${sevenzip_dir}/release.tar.xz"
            DESTINATION "${sevenzip_dir}" PATTERNS 7zz License.txt)
        list(APPEND sevenzip_tools "${sevenzip_dir}/7zz")
    endforeach()
    list(LENGTH sevenzip_tools sevenzip_count)
    if(sevenzip_count GREATER 1)
        file(MAKE_DIRECTORY "${sevenzip_root}/universal")
        execute_process(COMMAND /usr/bin/lipo -create ${sevenzip_tools} -output "${sevenzip_root}/universal/7zz"
            COMMAND_ERROR_IS_FATAL ANY)
        file(COPY "${sevenzip_dir}/License.txt" DESTINATION "${sevenzip_root}/universal")
        set(sevenzip_tools "${sevenzip_root}/universal/7zz")
    endif()
    set(BITSQUASH_7ZZ_EXECUTABLE "${sevenzip_tools}")
endif()

if(WIN32 AND BITSQUASH_FETCH_7ZIP AND NOT BITSQUASH_7ZZ_EXECUTABLE)
    set(sevenzip_root "${CMAKE_BINARY_DIR}/../dependencies/7zip-26.06/windows-x64")
    file(MAKE_DIRECTORY "${sevenzip_root}")
    file(DOWNLOAD "https://github.com/ip7z/7zip/releases/download/26.06/7zr.exe"
        "${sevenzip_root}/7zr.exe"
        EXPECTED_HASH SHA256=e80db2dad715a6c5adabe292d31ed54e11f4e9b99ca349827b50573b175891bc
        TLS_VERIFY ON TIMEOUT 60)
    file(DOWNLOAD "https://github.com/ip7z/7zip/releases/download/26.06/7z2606-x64.exe"
        "${sevenzip_root}/7z2606-x64.exe"
        EXPECTED_HASH SHA256=9b697f65ecc2d9b0152f5ee96d72dde522a7827690349d9307935dacf40f42ec
        TLS_VERIFY ON TIMEOUT 60)
    if(NOT EXISTS "${sevenzip_root}/7z.exe" OR NOT EXISTS "${sevenzip_root}/7z.dll" OR
       NOT EXISTS "${sevenzip_root}/License.txt")
        execute_process(COMMAND "${sevenzip_root}/7zr.exe" e "${sevenzip_root}/7z2606-x64.exe"
            "-o${sevenzip_root}" -y 7z.exe 7z.dll License.txt
            COMMAND_ERROR_IS_FATAL ANY OUTPUT_QUIET)
    endif()
    foreach(file 7z.exe 7z.dll License.txt)
        if(NOT EXISTS "${sevenzip_root}/${file}")
            message(FATAL_ERROR "Could not stage ${file} from the pinned Windows 7-Zip installer")
        endif()
    endforeach()
    set(BITSQUASH_7ZZ_EXECUTABLE "${sevenzip_root}/7z.exe")
endif()