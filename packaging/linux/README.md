# Linux / GNOME packaging

BitSquash supports GNOME and KDE on Fedora, Debian, Ubuntu (including Ubuntu
24.04 derivatives) and Arch Linux with native RPM, DEB and Pacman packages.
Flatpak, Snap and AppImage are intentionally not provided: GNOME Files
(Nautilus), GNOME Sushi and Dolphin load their extensions from directories
owned by the host desktop, which a self-contained app bundle cannot install
into.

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
| `/usr/share/bitsquash/kde-integration` | `bitsquash-kde` | Enables Dolphin menu and preset generation in the user's data directory |

Runtime requirements:

- Fedora: `7zip`, `nautilus-python`, `sushi` (recommended)
- Debian/Ubuntu: `7zip` or `p7zip-full`, `python3-nautilus`, `gnome-sushi`
  (recommended; Sushi 51+ is required for the Space-bar preview)
- Arch Linux: `7zip`, `nautilus-python`, `sushi` (optional, 51+ for previews)
- KDE: `dolphin` (the `bitsquash-kde` package depends on it)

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

## Arch Linux (Pacman)

The PKGBUILD builds the `bitsquash` and `bitsquash-gnome` packages against
Arch's system Qt 6:

```bash
sudo pacman -S --needed base-devel cmake ninja qt6-base qt6-webengine \
  qt6-webchannel qt6-declarative openssl nautilus-python sushi 7zip
packaging/linux/build_arch.sh
sudo pacman -U build/packages/bitsquash-*.pkg.tar.zst
```

The source archive, build tree and `PKGBUILD` copy live in `build/arch`, so
the checkout stays clean. Set `BITSQUASH_QT_ROOT` to build against a separate
Qt 6 kit, or pass `--nodeps` to `build_arch.sh` to skip `makepkg`'s dependency
check.

## Debian and Ubuntu (DEB)

The repository includes a standard `debian/` directory:

```bash
sudo apt build-dep .
dpkg-buildpackage -us -uc -b
sudo apt install ../bitsquash_*.deb ../bitsquash-gnome_*.deb
```

BitSquash needs Qt 6.4 or later (with WebEngine, PDF and WebChannel).
Debian 13 trixie (Qt 6.8), Ubuntu 26.04 (Qt 6.10) and Ubuntu 24.04 (Qt 6.4)
provide suitable system packages; Ubuntu 24.04's derivatives inherit them.
Ubuntu 24.04 ships GNOME Sushi 46, so the GNOME Files right-click menu works
there but the Sushi Space-bar preview needs Sushi 51+.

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

## Updates from the package manager and GitHub repositories

Linux builds do not check for updates inside BitSquash: the in-app update
check, its menu item and update settings are disabled. Updates come from the
distribution package manager.

### One-command installation

```bash
curl -fsSL https://kestermckinney.github.io/BitSquash/install.sh | bash
```

The installer detects Ubuntu 24.04 (and its derivatives), Debian 13, Fedora
44/45 or Arch Linux, adds the signing key and package repository, and lets you
choose which desktop integration packages to install:

- `bitsquash` — the app and command-line tool (always installed)
- `bitsquash-gnome` — GNOME Files menu and Sushi preview
- `bitsquash-kde` — Dolphin context menu, presets and menu levels

For non-interactive use, or to choose packages in advance:

```bash
curl -fsSL https://kestermckinney.github.io/BitSquash/install.sh | bash -s -- --yes
curl -fsSL https://kestermckinney.github.io/BitSquash/install.sh | bash -s -- --gnome
curl -fsSL https://kestermckinney.github.io/BitSquash/install.sh | bash -s -- --core-only
```

`--all` installs every available `bitsquash-<desktop>` integration package.
The script discovers packages whose names follow that pattern, so new desktop
integrations are offered without changing the installer. On Arch Linux the
installer runs `pacman -Syu` so adding the repository does not cause a partial
upgrade.

The `Linux Packages` workflow (`.github/workflows/packages.yml`) builds signed
repositories on each published GitHub release, or when run by hand, and
deploys them to GitHub Pages at:

- `https://kestermckinney.github.io/BitSquash/apt/noble` — Ubuntu 24.04 and
  its derivatives (`noble`, `amd64`)
- `https://kestermckinney.github.io/BitSquash/apt/trixie` — Debian 13
  (`trixie`, `amd64`)
- `https://kestermckinney.github.io/BitSquash/rpm/44/x86_64` and
  `rpm/45/x86_64` — Fedora 44/45 (x86_64)
- `https://kestermckinney.github.io/BitSquash/arch/x86_64` — Arch Linux
- `https://kestermckinney.github.io/BitSquash/key.asc` — the signing key

One-time setup in the GitHub repository:

1. Create a signing key without a passphrase (or add
   `PACKAGE_GPG_PASSPHRASE` as a second secret) and store the private key:

   ```bash
   export GNUPGHOME="$(mktemp -d)"
   gpg --batch --passphrase '' --quick-generate-key \
     "BitSquash Packages <packages@bitsquash.invalid>" ed25519 sign never
   gpg --armor --export-secret-keys "BitSquash Packages" > package-signing-key.asc
   gh secret set PACKAGE_GPG_PRIVATE_KEY < package-signing-key.asc
   rm package-signing-key.asc
   ```

2. In **Settings > Pages > Build and deployment**, set **Source** to
   **GitHub Actions**.

3. Publish a release (or run **Linux Packages** from the Actions tab).

Packages from the repository:

Ubuntu 24.04 and derivatives (Linux Mint 22, Pop!_OS 24.04, elementary OS 8,
Zorin OS 18, and newer derivatives based on Ubuntu 24.04):

```bash
sudo install -d -m 755 /etc/apt/keyrings
curl -fsSL https://kestermckinney.github.io/BitSquash/key.asc |
  sudo gpg --dearmor -o /etc/apt/keyrings/bitsquash.gpg
echo 'deb [signed-by=/etc/apt/keyrings/bitsquash.gpg] https://kestermckinney.github.io/BitSquash/apt/noble noble main' |
  sudo tee /etc/apt/sources.list.d/bitsquash.list
sudo apt update
sudo apt install bitsquash bitsquash-gnome
```

Ubuntu 24.04's GNOME Sushi is version 46, so the Files menu works there but
the Sushi Space-bar preview needs Sushi 51+.

Debian 13 (trixie):

```bash
sudo install -d -m 755 /etc/apt/keyrings
curl -fsSL https://kestermckinney.github.io/BitSquash/key.asc |
  sudo gpg --dearmor -o /etc/apt/keyrings/bitsquash.gpg
echo 'deb [signed-by=/etc/apt/keyrings/bitsquash.gpg] https://kestermckinney.github.io/BitSquash/apt/trixie trixie main' |
  sudo tee /etc/apt/sources.list.d/bitsquash.list
sudo apt update
sudo apt install bitsquash bitsquash-gnome
```

Fedora 44/45:

```bash
sudo rpm --import https://kestermckinney.github.io/BitSquash/key.asc
sudo tee /etc/yum.repos.d/bitsquash.repo <<'EOF'
[bitsquash]
name=BitSquash
baseurl=https://kestermckinney.github.io/BitSquash/rpm/$releasever/$basearch/
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey=https://kestermckinney.github.io/BitSquash/key.asc
EOF
sudo dnf install bitsquash bitsquash-gnome
```

Arch Linux:

```bash
curl -fsSL https://kestermckinney.github.io/BitSquash/key.asc -o /tmp/bitsquash-key.asc
sudo pacman-key --add /tmp/bitsquash-key.asc
sudo pacman-key --lsign-key "$(gpg --show-keys --with-colons /tmp/bitsquash-key.asc |
  awk -F: '/^fpr/{print $10; exit}')"
```

Add these lines to `/etc/pacman.conf`:

```ini
[bitsquash]
SigLevel = Required DatabaseOptional
Server = https://kestermckinney.github.io/BitSquash/arch/$arch
```

Then update and install:

```bash
sudo pacman -Syu bitsquash
```

The repository helpers are `packaging/linux/build_apt_repo.sh`,
`packaging/linux/build_dnf_repo.sh` and `packaging/linux/build_pacman_repo.sh`.
They assume the signing key is already imported and that `GPG_KEY_ID` (plus
optional `GPG_PASSPHRASE` or `GPG_PASSPHRASE_FILE`) is set. The one-command
installer source is `packaging/linux/install.sh` and is copied to the Pages
site by the workflow.

## Build and test from source on Linux

Dependencies (Fedora):

```bash
sudo dnf install cmake ninja-build gcc-c++ qt6-qtbase-devel \
  qt6-qtwebengine-devel qt6-qtpdf-devel qt6-qtwebchannel-devel \
  qt6-qttools-devel openssl-devel 7zip nautilus-python sushi
```

Dependencies (Ubuntu 24.04 / Debian 13 / Ubuntu 26.04):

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
The actions are grouped under a **BitSquash** submenu. Selecting several files
and folders offers **Compress** for the whole group, and selecting several
archives offers the extract and test actions for each archive. Only local
`file://` selections are shown; actions on GVfs URIs (`sftp://`, `smb://`,
etc.) are hidden in this release.

## KDE (Dolphin)

Install the `bitsquash-kde` package (or choose it in `install.sh`). BitSquash
generates its Dolphin service menus from the same integration settings as the
GNOME Files menu:

- **No Menus** — remove generated BitSquash menus.
- **Basic Menus** — Open in BitSquash, Compress, Extract and Extract Here.
- **Advanced Menus** — add presets, Extract to Desktop, Test and Checksums.

The menus are written to the user directory for the running Plasma version:

- Plasma 6: `$XDG_DATA_HOME/kio/servicemenus/bitsquash-archive.desktop` and
  `bitsquash-compress.desktop`
- Plasma 5: `$XDG_DATA_HOME/kservices5/ServiceMenus/...`

`publishPresets()` rewrites these files on startup and whenever presets,
archive types or the right-click menu level change, then refreshes the menu
cache with `kbuildsycoca6`/`kbuildsycoca5` when available. No root access is
needed for menu updates; the package only installs the integration marker.
The menu is a **BitSquash** submenu and passes every selected file to the
action (`%F`), so selecting several files and folders compresses them into one
archive, and selecting several archives can extract or test the group.

## Overrides for packaging

| CMake / environment variable | Default | Use |
| --- | --- | --- |
| `CMAKE_INSTALL_PREFIX` | `/usr/local` | Use `/usr` for distro packages |
| `BITSQUASH_QT_ROOT` | auto-detect | Qt 6 kit with WebEngine/PDF/WebChannel |
| `BITSQUASH_7ZZ_EXECUTABLE` | system `7z`/`7zz` | Bundle a pinned 7-Zip helper |
| `BITSQUASH_PACKAGE_DIR` | `build/packages` | Output directory for deb/rpm/pacman scripts |
| `BITSQUASH_RPM_TOPDIR` | `build/rpm` | rpmbuild top directory |
| `BITSQUASH_ARCH_BUILDDIR` | `build/arch` | Arch PKGBUILD build directory |
