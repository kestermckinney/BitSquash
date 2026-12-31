# Linux / GNOME packaging

BitSquash supports GNOME on Fedora, Debian and Ubuntu with native RPM and DEB
packages. Flatpak and AppImage are intentionally not provided: GNOME Files
(Nautilus) and GNOME Sushi load their plugins from directories owned by the
host desktop, which a self-contained app bundle cannot install into.

## What the packages install

| Path | Package | Purpose |
| --- | --- | --- |
| `/usr/bin/bitsquash` | `bitsquash` | Command-line tool |
| `/usr/bin/bitsquash-gui` | `bitsquash` | Desktop application |
| `/usr/share/applications/org.bitsquash.BitSquash.desktop` | `bitsquash` | Open With, MIME associations, `bitsquash://` handler |
| `/usr/share/dbus-1/services/org.bitsquash.BitSquash.service` | `bitsquash` | Single-instance activation and file-manager actions |
| `/usr/share/icons/hicolor/.../org.bitsquash.BitSquash.{svg,png}` | `bitsquash` | Application icon |
| `/usr/share/metainfo/org.bitsquash.BitSquash.metainfo.xml` | `bitsquash` | AppStream metadata for GNOME Software |
| `/usr/lib/sushi/plugins-1/bitsquash-sushi.js` | `bitsquash` | Sushi 51+ Space-bar archive preview |
| `/usr/share/nautilus-python/extensions/bitsquash-nautilus.py` | `bitsquash-gnome` | GNOME Files right-click menu |

Runtime requirements:

- Fedora: `7zip`, `nautilus-python`, `sushi` (recommended)
- Debian/Ubuntu: `7zip` or `p7zip-full`, `python3-nautilus`, `gnome-sushi`
  (recommended)

The Nautilus extension is thin: it detects archives and sends actions to
`bitsquash-gui` over the same `bitsquash://` / D-Bus action protocol used by
the CLI. The Sushi plugin runs `bitsquash list --json`, then extracts one
selected preview file at a time to a temporary folder with
`bitsquash extract` to show image, text and PDF previews with the same
navigation/slideshow controls as the Windows Explorer and Finder previews.
It never modifies the archive, never extracts the whole archive for a
preview, and never prompts for passwords.

After installing or updating the extension, restart the file manager once:

```bash
nautilus -q
```

## Fedora (RPM)

From a checkout with the Fedora build dependencies (`dnf builddep` reads the
spec):

```bash
sudo dnf builddep packaging/linux/fedora/bitsquash.spec
packaging/linux/build_rpm.sh
# packages are in build/packages/
sudo dnf install build/packages/bitsquash-*.rpm
```

The spec builds with CMake/Ninja against the distribution Qt 6 packages. If
`BITSQUASH_QT_ROOT` points to another Qt 6 kit with WebEngine, QRhi, PDF and
WebChannel, the build uses it.

## Debian and Ubuntu (DEB)

The repository includes a standard `debian/` directory:

```bash
sudo apt build-dep .
dpkg-buildpackage -us -uc -b
sudo apt install ../bitsquash_*.deb ../bitsquash-gnome_*.deb
```

BitSquash needs Qt 6.5 or later (with WebEngine, PDF and WebChannel).
Debian 13 trixie (Qt 6.8) and Ubuntu 26.04 (Qt 6.10) provide suitable system
packages. Ubuntu 24.04 ships Qt 6.4, so use a newer Qt kit or build on a newer
Ubuntu release there. The GitHub Linux CI uses Qt 6.11.1 with the install-qt
action on `ubuntu-24.04`.

`debian/rules` uses `dh_shlibdeps` so library dependencies are derived from the
actual binaries on the build distribution. `python3-nautilus` is a dependency
of `bitsquash-gnome`; `gnome-sushi` is recommended for archive previews.

For CI or a quick local artifact from a non-Debian host, the helper script
stages the CMake install and writes standard `ar`-based `.deb` files:

```bash
python3 packaging/linux/build_deb.py --qt-root /path/to/Qt
# packages are in build/packages/
```

The helper uses `7zip | p7zip-full`, `hicolor-icon-theme` and basic C/C++
runtime dependencies; use `dpkg-buildpackage` for distribution-quality shlib
dependencies.

## Build and test from source on Linux

Dependencies (Fedora):

```bash
sudo dnf install cmake ninja-build gcc-c++ qt6-qtbase-devel \
  qt6-qtwebengine-devel qt6-qtpdf-devel qt6-qtwebchannel-devel \
  qt6-qttools-devel openssl-devel 7zip nautilus-python sushi
```

Dependencies (Debian 13 / Ubuntu 26.04):

```bash
sudo apt install build-essential cmake ninja-build pkg-config libssl-dev \
  zlib1g-dev libbz2-dev libxml2-dev liblzma-dev libzstd-dev libgl1-mesa-dev \
  qt6-base-dev qt6-webengine-dev qt6-pdf-dev qt6-webchannel-dev \
  qt6-webengine-dev-tools qml6-module-qtwebengine \
  7zip python3-nautilus gnome-sushi
```

The exact Qt package names vary by release; `qt6-webengine-dev-tools` and
runtime QML/WebEngine resources are needed for the Qt WebEngine page. Then run:

```bash
cmake -S . -B build/linux -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build/linux
QT_QPA_PLATFORM=offscreen QTWEBENGINE_CHROMIUM_FLAGS=--disable-gpu \
  ctest --test-dir build/linux --output-on-failure
python3 tests/nautilus_extension_test.py
cmake --install build/linux
```

For a self-contained local prefix, set `CMAKE_INSTALL_PREFIX` and add the
bin directory to `PATH`. The D-Bus action transport also works when
`bitsquash-gui` is started directly with:

```bash
bitsquash-gui --bitsquash-action extract-here -- /path/to/archive.zip
```

## GNOME Files menu

Settings → **Integration** → **GNOME Files** controls the right-click menu:

- **No Menus** — hide all BitSquash menu items.
- **Basic Menus** — open, compress, extract and Extract Here.
- **Advanced Menus** — add presets, Extract to Desktop, Test and Checksums.

The settings are published to `$XDG_CONFIG_HOME/BitSquash/nautilus.json`
together with the current preset names, so changes reach Files immediately.
Only local `file://` selections are shown; actions on GVfs URIs (`sftp://`,
`smb://`, etc.) are hidden in this release.

## Overrides for packaging

| CMake / environment variable | Default | Use |
| --- | --- | --- |
| `CMAKE_INSTALL_PREFIX` | `/usr/local` | Use `/usr` for distro packages |
| `BITSQUASH_QT_ROOT` | auto-detect | Qt 6 kit with WebEngine/PDF/WebChannel |
| `BITSQUASH_7ZZ_EXECUTABLE` | system `7z`/`7zz` | Bundle a pinned 7-Zip helper |
| `BITSQUASH_PACKAGE_DIR` | `build/packages` | Output directory for deb/rpm scripts |
| `BITSQUASH_RPM_TOPDIR` | `build/rpm` | rpmbuild top directory |
