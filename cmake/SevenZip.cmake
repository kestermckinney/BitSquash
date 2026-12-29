option(BITSQUASH_FETCH_7ZIP "Download the pinned 7-Zip console tool for macOS" OFF)
set(BITSQUASH_7ZZ_EXECUTABLE "" CACHE FILEPATH "Path to a 7-Zip 7zz executable to bundle")
if(APPLE AND BITSQUASH_FETCH_7ZIP AND NOT BITSQUASH_7ZZ_EXECUTABLE)
    set(sevenzip_dir "${CMAKE_BINARY_DIR}/../dependencies/7zip-26.06")
    file(MAKE_DIRECTORY "${sevenzip_dir}")
    set(sevenzip_sha b6f17920b4240940461dac8ef4009891881ac44d2a5ead625ede2ec8472185dd)
    file(DOWNLOAD "https://github.com/ip7z/7zip/releases/download/26.06/7z2606-mac.tar.xz"
        "${sevenzip_dir}/release.tar.xz" EXPECTED_HASH "SHA256=${sevenzip_sha}" TLS_VERIFY ON TIMEOUT 60)
    file(ARCHIVE_EXTRACT INPUT "${sevenzip_dir}/release.tar.xz"
        DESTINATION "${sevenzip_dir}" PATTERNS 7zz License.txt)
    set(BITSQUASH_7ZZ_EXECUTABLE "${sevenzip_dir}/7zz")
endif()
