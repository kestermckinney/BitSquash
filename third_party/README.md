# Archive libraries

The engine builds libzip, libarchive, Brotli, Zstandard and liblzma from these source trees. BitSquash uses the platform SDK for zlib, bzip2 and XML on macOS. The archive code links into the app and CLI. Both use the same engine.

| Library | Pinned upstream source | Use |
| --- | --- | --- |
| libzip | [v1.12.1](https://github.com/nih-at/libzip/tree/v1.12.1) | ZIP read and write |
| libarchive | [v3.8.12](https://github.com/libarchive/libarchive/tree/v3.8.12) | Archive formats and filters, including RAR and RAR5 reads |
| Brotli | [v1.2.1](https://github.com/google/brotli/tree/v1.2.1) | Brotli streams |
| Zstandard | [v1.5.7](https://github.com/facebook/zstd/tree/v1.5.7) | Zstandard streams |
| XZ Utils | [v5.8.2](https://github.com/tukaani-project/xz/tree/v5.8.2) | liblzma compression and decompression |

BitSquash patches the libzip and libarchive CMake files to use the in-tree liblzma and Zstandard targets. Each upstream tree retains its licensing files. The archive backend requires built-in compression filters and rejects a filter configuration that would launch a program.

The following pinned upstream trees are present for future format integration and are excluded from the build. Their upstream source and license files are available for review before integration and release.

| Library | Pinned upstream source |
| --- | --- |
| XADMaster | [2e41cd0e1f65](https://github.com/MacPaw/XADMaster/tree/2e41cd0e1f656393faf00c644ec5e296d2c432fd) |
| UniversalDetector | [4eb832d99962](https://github.com/MacPaw/universal-detector/tree/4eb832d999628edcd3d134e46bd35357c8c99a85) |
| libdmg-hfsplus | [7ac55ec64c96](https://github.com/planetbeing/libdmg-hfsplus/tree/7ac55ec64c96f7800d9818ce64c79670e7f02b67) |
| libvhdi | [c155f0467678](https://github.com/libyal/libvhdi/tree/c155f0467678eed23bffb92b67c4996305140002) |
| libvmdk | [c159c32306dd](https://github.com/libyal/libvmdk/tree/c159c32306dda5b9b37d8e150917832d8aae1674) |
| libqcow | [9236362689ee](https://github.com/libyal/libqcow/tree/9236362689eee162696e7b403398588833525191) |
| libfsapfs | [f5f7bff407c2](https://github.com/libyal/libfsapfs/tree/f5f7bff407c2e82c9c6e47e6d53c16bbf6b28518) |
| libfshfs | [f3ec0633b6b1](https://github.com/libyal/libfshfs/tree/f3ec0633b6b1abe187f5590d3a57f51ba5a538f4) |

### Optional 7-Zip console tool

The macOS build can bundle the upstream 7-Zip console executable as a separate process. Configure with `-DBITSQUASH_FETCH_7ZIP=ON` to download the pinned 26.06 release and verify its SHA-256 digest, or set `BITSQUASH_7ZZ_EXECUTABLE` to an existing `7zz` binary. The bundled executable uses its own upstream license. The build copies the release's license notice alongside the app resources.

[Upstream 7-Zip 26.06 release and source](https://github.com/ip7z/7zip/releases/tag/26.06)
