# Releasing BitSquash

BitSquash is a direct download from GitHub: a notarized installer (`.pkg`) and a
disk image (`.dmg`) that contains it. It is not offered in the Mac App Store or
the Microsoft Store.

| Workflow | Starts when | Does |
| --- | --- | --- |
| `.github/workflows/ci.yml` | A pull request opens or changes, or `main` changes | Builds BitSquash and runs all tests |
| `.github/workflows/release.yml` | You push a tag such as `v0.2.0` | Runs all tests, builds, signs and notarizes the macOS installer, builds the Windows installer, and attaches them to a **draft** GitHub release |
| `.github/workflows/packages.yml` | You publish a GitHub release, or run it by hand | Builds signed APT (Ubuntu 24.04, Debian 13), DNF (Fedora 44/45) and Pacman (Arch) repositories and deploys them to GitHub Pages |

Run **Release** by hand from the Actions tab to build an installer without
touching a release. It stays available for 14 days.

## Make a release

1. Set the version in the `project()` line of `CMakeLists.txt` and update
   `debian/changelog` to `<version>-1` for the Linux packages.
2. Rewrite `packaging/RELEASE_NOTES.md`. Its first line must name the version.
3. Merge to `main`, then tag and push:

   ```bash
   git tag v0.2.0
   git push origin v0.2.0
   ```

4. Download the `.dmg` and the Windows `Setup.exe` from the draft release and try them.
5. Publish the draft. BitSquash's **Check for Updates** finds the release only
   then, and the **Linux Packages** workflow publishes the Ubuntu 24.04,
   Debian 13, Fedora 44/45 and Arch package repositories to GitHub Pages.

The update check and the downloads work for other people only while the
repository is public. The GPL also asks you to offer the source code of each
release to the people who get it.

## Help

BitSquash Help is `help/index.html`. Its pictures come from the real windows. If a
pictured window changed, make them again and look at them before you commit:

```bash
cmake --build build/debug --target help-pictures
```

This needs Qt 6.8 or later, and on a Mac a Retina display. On Windows it leaves out the
Quick Look and Welcome pictures, which show macOS features. It stops if a picture
would show your home folder. Windows open and close by
themselves for about 20 seconds. To add a topic, add an `<article>` to the page.
If the app opens the topic itself, also add it to `src/ui/HelpWindow.h`.

## One-time setup

Add these under Settings > Secrets and variables > Actions. They are the same
values as in the Project Notes repository, but GitHub cannot show or copy
existing secrets, so enter them again.

| Secret | Contents |
| --- | --- |
| `APPLE_DEVELOPER_ID_P12` | Base64 of one `.p12` with **Developer ID Application** and **Developer ID Installer**, each with its private key |
| `APPLE_DEVELOPER_ID_P12_PASSWORD` | Its export password |
| `ASC_API_KEY_ID` | App Store Connect API key ID, used only to notarize |
| `ASC_API_ISSUER_ID` | Its issuer ID |
| `ASC_API_KEY_P8` | The text of `AuthKey_<KEYID>.p8` |

To make the `.p12`, select both certificates in Keychain Access, choose File >
Export Items, and set a password. Then set the secrets without showing them:

```bash
base64 -i Certificates.p12 | gh secret set APPLE_DEVELOPER_ID_P12
gh secret set APPLE_DEVELOPER_ID_P12_PASSWORD
gh secret set ASC_API_KEY_ID
gh secret set ASC_API_ISSUER_ID
gh secret set ASC_API_KEY_P8 < AuthKey_XXXXXXXXXX.p8
```

## Build the installer on your Mac

```bash
packaging/macos/build_installer.sh --all          # signed and notarized
packaging/macos/build_installer.sh --sign --dmg   # signed, not sent to Apple
```

The results are in `build/installer/output`. You need Ninja and a Qt 6.11.1 kit
in `~/Qt` with **Qt WebEngine** and **Qt PDF**, which the Qt Maintenance Tool
lists under Extensions. Homebrew's Qt does not work here because it supports
only one processor type. Notarizing uses the keychain profile
`ProjectNotes-Notarize`. Set `NOTARIZE_KEYCHAIN_PROFILE` to use another one.

## Windows installer

Windows uses the Project Notes packaging convention. Build from the Windows
CMake preset, then run `packaging\windows\build_installer.bat`. The batch file
calls the CMake `deploy` target and NSIS. The resulting
`BitSquash-<version>-Windows-x64-Setup.exe` installs for the current user under
`%LOCALAPPDATA%\Programs\BitSquash`.

The release workflow signs the Windows installer only if the secrets
`WINDOWS_SIGNING_PFX` and `WINDOWS_SIGNING_PASSWORD` exist. Otherwise it releases an
unsigned installer, and Windows can warn people who run it.

Set `BITSQUASH_WINDOWS_PUBLISHER` at CMake configure time to the signing
certificate subject and set `BITSQUASH_SIGNING_THUMBPRINT` in the packaging
environment for signed builds. The signing certificate must be available to
SignTool and trusted on the test system. The signed build includes the Windows 11
Explorer identity package. An unsigned development installer puts the same menu
under **Show more options**. Explorer loads that menu itself, so the installer keeps its DLL in the `menu` folder, away from the app files that an update replaces. The installer calls these options **Explorer Menus** and **Explorer Previews** (ZIP, 7z and TAR). **Command Line** is off by default and puts the `bitsquash` command on the PATH of the user. Explorer on Arm PCs needs an Arm64
menu and preview handler, so the build makes them next to the x64 ones and the installer registers the ones that fit the PC. The Windows preset fetches the pinned x64 7-Zip console helper. To use your own copy, set
`BITSQUASH_7ZZ_EXECUTABLE` to a Windows x64 console executable and place its
companion `7z.dll` and license next to it as applicable.

## Linux / GNOME and KDE packages

Linux releases are native packages only (no AppImage or Flatpak), because
GNOME Files, Sushi and Dolphin load extensions from host desktop directories.

- Fedora: `packaging/linux/build_rpm.sh` builds `bitsquash`, `bitsquash-gnome`
  and `bitsquash-kde` RPMs in `build/packages/`. The spec lists Fedora
  BuildRequires and runtime dependencies (`7zip`, `nautilus-python`,
  recommended `sushi`, and Dolphin for KDE integration).
- Debian/Ubuntu (including Ubuntu 24.04 derivatives): `dpkg-buildpackage -us -uc -b`
  uses the `debian/` directory and produces `bitsquash`, `bitsquash-gnome` and
  `bitsquash-kde` `.deb` files. `packaging/linux/build_deb.py` can create the
  same package split from a CMake staging tree on a non-Debian CI runner.
- Arch Linux: `packaging/linux/build_arch.sh` builds `bitsquash`,
  `bitsquash-gnome` and `bitsquash-kde` `.pkg.tar.zst` packages in
  `build/packages/` using the PKGBUILD in `packaging/linux/arch/`.

Linux builds do not check for updates inside the app; updates come from the
package manager. The `Linux Packages` workflow publishes signed Ubuntu 24.04,
Debian 13, Fedora 44/45 and Arch repositories to GitHub Pages. See
[Linux / GNOME packaging](linux/README.md#updates-from-the-package-manager-and-github-repositories)
for the one-time signing key and Pages setup.

The core package installs the desktop entry, AppStream metadata, D-Bus service
and icons. `bitsquash-gnome` adds the Nautilus menu provider; the `bitsquash`
package includes the Sushi 51+ preview plugin in `/usr/lib/sushi/plugins-1`.
`bitsquash-kde` enables BitSquash to generate its Dolphin service menus in the
user's data directory. Run `python3 tests/nautilus_extension_test.py`, validate
the desktop and AppStream files with `desktop-file-validate` and
`appstreamcli validate --no-net`, run `build/linux/bin/bitsquash-linux-tests`,
and test a restart of GNOME Files/Dolphin after installing the new extension.
See [Linux / GNOME packaging](linux/README.md).
