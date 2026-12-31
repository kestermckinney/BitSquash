# Third-party software in BitSquash

BitSquash is Copyright (C) 2026 Paul McKinney and licensed under the GNU General
Public License, version 3 or (at your option) any later version. See `LICENSE`.

The app also contains the software below. In the app, the license texts are in
`BitSquash.app/Contents/Resources/Licenses`.

| Software | License | Text |
| --- | --- | --- |
| [Qt](https://www.qt.io) | LGPL-3.0 or GPL-3.0 | `LICENSE` (GPL-3.0) |
| [Qt WebEngine](https://doc.qt.io/qt-6/qtwebengine-licensing.html), which contains Chromium | LGPL-3.0 or GPL-3.0; Chromium parts under BSD and other licenses | Listed on the linked page |
| [Qt PDF](https://doc.qt.io/qt-6/qtpdf-licensing.html), which contains PDFium | LGPL-3.0 or GPL-3.0; PDFium parts under BSD and other licenses | Listed on the linked page |
| [libzip](https://libzip.org) | BSD-3-Clause | `third_party/libzip/LICENSE` |
| [libarchive](https://libarchive.org) | BSD-2-Clause and others | `third_party/libarchive/COPYING` |
| [Brotli](https://github.com/google/brotli) | MIT | `third_party/brotli/LICENSE` |
| [XZ Utils](https://tukaani.org/xz/) (liblzma) | 0BSD | `third_party/xz/COPYING` |
| [Zstandard](https://facebook.github.io/zstd/) | BSD-3-Clause | `third_party/zstd/LICENSE` |
| [7-Zip](https://www.7-zip.org) (`7zz`, a separate program) | LGPL-2.1-or-later, BSD, and the unRAR restriction | `License.txt` of the 7-Zip release |
| [zlib](https://zlib.net/) (Windows build) | zlib | vcpkg `share/zlib/copyright` |
| [bzip2](https://sourceware.org/bzip2/) (Windows build) | bzip2-1.0.6 | vcpkg `share/bzip2/copyright` |
| [libxml2](https://gitlab.gnome.org/GNOME/libxml2/) (Windows build) | MIT | vcpkg `share/libxml2/copyright` |
| [Gabarito](https://github.com/naipefoundry/gabarito) (title font) | OFL-1.1 | [Open Font License](https://openfontlicense.org) |

The other folders in `third_party` hold source code that is not part of the app
today. Each has its own license file.
