# BitSquash

[![License](https://img.shields.io/badge/License-GPL%203.0%20or%20later-blue?style=for-the-badge)](LICENSE)
[![Tests](https://img.shields.io/github/actions/workflow/status/kestermckinney/BitSquash/ci.yml?branch=main&style=flat-square&label=Tests)](https://github.com/kestermckinney/BitSquash/actions/workflows/ci.yml)

[Project site](https://kestermckinney.github.io/projects/bitsquash.html) · [Latest release](https://github.com/kestermckinney/BitSquash/releases/latest) · [Report a problem](https://github.com/kestermckinney/BitSquash/issues)

BitSquash is a free archive manager for macOS, Windows and Linux. It creates,
opens and edits ZIP and 7-Zip archives, and works from its own window, from the
file manager or from the command line.

<picture>
  <source media="(prefers-color-scheme: dark)" srcset="help/images/open-archive-dark.png">
  <img src="help/images/open-archive-light.png" alt="The BitSquash window with an open archive">
</picture>

## What BitSquash does

- **Archives:** opens, creates and edits ZIP and 7-Zip files, and opens or creates TAR, XAR, ISO and DMG files.
- **Changes without unpacking:** add, move, rename, edit or delete files inside an archive.
- **Passwords:** encrypts archives and keeps their passwords in an encrypted vault.
- **Presets and a queue:** save the options you use often, and work on several archives at once.
- **Finder / File Explorer / GNOME Files:** right-click to compress or extract, and press Space to look inside an archive (Sushi 51+ on GNOME).
- **Automation:** Shortcuts, AppleScript, `bitsquash://` links and a command-line tool.

## Install

### macOS

BitSquash needs macOS 13 or later, on Apple silicon or Intel.

1. Download the `.dmg` from the [latest release](https://github.com/kestermckinney/BitSquash/releases/latest).
2. Open it, then open the `.pkg` inside.

For instructions, choose **Help > BitSquash Help** in the app or press **⌘?**.

### Linux / GNOME and KDE (Fedora, Debian, Ubuntu, Arch)

Native packages install the app, CLI, D-Bus activation, MIME associations and
GNOME Files (Nautilus) or Dolphin integration. Linux builds update through the
OS package manager; BitSquash does not check for updates inside the app on
Linux.

- Ubuntu 24.04 derivatives, Debian 13, Fedora 44/45, and Arch Linux: run the
  [one-command installer](packaging/linux/README.md#updates-from-the-package-manager-and-github-repositories):

  ```bash
  curl -fsSL https://kestermckinney.github.io/BitSquash/install.sh | bash
  ```

  It adds the hosted repository and lets you choose the GNOME or KDE
  integration package.
- Or build manually:
  - Fedora: `packaging/linux/build_rpm.sh`, then install `bitsquash-*.rpm`.
  - Debian/Ubuntu: `dpkg-buildpackage -us -uc -b` at the repository root, then
    install `bitsquash_*.deb`, `bitsquash-gnome_*.deb` or `bitsquash-kde_*.deb`.
  - Arch Linux: `packaging/linux/build_arch.sh`, then install
    `build/packages/bitsquash-*.pkg.tar.zst`.

The `bitsquash-gnome` package adds the **Compress / Extract / Open in
BitSquash** right-click menu in GNOME Files, and Sushi 51+ gets a read-only
Space-bar archive preview that shows image, text and PDF files inside the
archive in turn, with Previous/Play/Next controls and the archive file list.
Ubuntu 24.04 ships GNOME Sushi 46, so the right-click menu works there but the
Space-bar preview needs Sushi 51+.

The `bitsquash-kde` package adds the BitSquash submenu to Dolphin with
compress, extract, presets, tests and checksums. See
[Linux / GNOME packaging](packaging/linux/README.md) for requirements and
build details.

## Command line

```bash
bitsquash compress ./folder --out archive.zip --level 6
bitsquash list archive.zip
bitsquash extract archive.zip --to ./out
```

Run `bitsquash help` for all commands.

## Build from source

You need:

- Xcode, CMake 3.25 or later, and Ninja (`brew install cmake ninja`)
- Qt 6.11.1 for macOS in `~/Qt`, with **Qt WebEngine** and **Qt PDF**

The Qt Maintenance Tool lists the last two under Extensions. You can also add them in Terminal:

```bash
~/Qt/MaintenanceTool.app/Contents/MacOS/MaintenanceTool install \
  extensions.qtwebengine.6111.clang_64 extensions.qtpdf.6111.clang_64
```

### Sublime Text

Open `bitsquash.sublime-project`, choose **Tools > Build System > BitSquash** and
press **⌘B** for a Debug build. **Tools > Build With** also lists Release builds,
running, testing and the installer.

### Qt Creator

Open `CMakeLists.txt` and select the **Qt 6.11.1 for macOS** kit. Leave the
**Debug (Ninja)** and **Release (Ninja)** presets unselected, because they build
in other folders. For 7-Zip support, turn on `BITSQUASH_FETCH_7ZIP` in the CMake
settings.

Sublime Text and Qt Creator share these folders:

| Build | Folder |
| --- | --- |
| Debug | `build/Qt_6_11_1_for_macOS_Debug` |
| Release | `build/Qt_6_11_1_for_macOS_Release` |

### Terminal

The CMake presets use Homebrew's Qt (`brew install qt`) and build in `build/debug`
and `build/release`:

```bash
cmake --preset debug -DBITSQUASH_FETCH_7ZIP=ON
cmake --build build/debug
ctest --test-dir build/debug
```

### Installer

```bash
packaging/macos/build_installer.sh --sign --dmg   # signed, not sent to Apple
packaging/macos/build_installer.sh --all          # signed and notarized
```

The results are in `build/installer/output`. Signing needs Developer ID
certificates. See [Releasing BitSquash](packaging/RELEASING.md) for the setup and
the release steps.

## Learn more

- [Project site](https://kestermckinney.github.io/projects/bitsquash.html)
- [Architecture and design](Architecture_Design.md)
- [Releasing BitSquash](packaging/RELEASING.md)
- [Third-party software](THIRD_PARTY_NOTICES.md)

## License

Copyright (C) 2026 Paul McKinney.

Licensed under the [GNU General Public License](LICENSE), version 3 or, at your
option, any later version.

### Windows x64

Install Visual Studio 2022 with Desktop development with C++ and the MSVC ARM64
build tools (or configure with `-DBITSQUASH_ARM64_PREVIEW=OFF`), CMake 3.25 or
later, and the Qt 6 MSVC 2022 x64 kit with Qt WebEngine, PDF, and WebChannel.
Bootstrap vcpkg and set `VCPKG_ROOT` to its checkout. Set `BITSQUASH_QT_ROOT`
to the Qt kit directory, then run the following in PowerShell.

```powershell
cmake --preset windows-x64
cmake --build --preset windows-debug
ctest --preset windows-debug
```

The Windows preset fetches the pinned 7-Zip console helper. The Release build uses the `windows-release` build preset. With NSIS on
`PATH`, run `packaging\windows\build_installer.bat` to stage the Release
build and compile the per-user installer.

### Linux / GNOME

Install CMake 3.25+, Ninja, a C++20 compiler, OpenSSL headers, and Qt 6 with
Widgets, WebEngine, WebChannel, PDF, Network, DBus and DBus tools (on Fedora:
`qt6-qtbase-devel qt6-qtwebengine-devel qt6-qtpdf-devel qt6-qtwebchannel-devel
qt6-qttools-devel openssl-devel`). Runtime 7-Zip support uses `7zip` (provides
`7z`) or a bundled `7zz`.

```bash
cmake --preset linux-debug -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build --preset linux-debug
QT_QPA_PLATFORM=offscreen QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu \
  ctest --preset linux-debug
python3 tests/nautilus_extension_test.py
cmake --install build/linux-debug
```

BitSquash needs Qt 6.4 or later with WebEngine, PDF and WebChannel. Ubuntu
24.04 and Debian 12 ship Qt 6.4; set `CMAKE_PREFIX_PATH` to a newer Qt kit if
your system packages are older.

GNOME Files integration is installed under `/usr/share/nautilus-python/extensions`
and the Sushi preview under `/usr/lib/sushi/plugins-1`; both are enabled by the
distribution package. The D-Bus service `org.bitsquash.BitSquash` provides
single-instance activation and lets GNOME Files send trusted local actions.
AppImage and Flatpak are not supported because GNOME Files extensions must be
installed into the host desktop's plugin directory.
