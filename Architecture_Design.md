**Architecture Plan: Cross-Platform ZIP Handler with Qt/C++**
**Application:** BitSquash  
**Core Stack:** Qt 6 (Widgets + optional Quick later) + C++20  
**Primary Goal:** Native-feeling desktop application for creating, browsing, extracting, and managing ZIP archives, with progressive deep integration into each platform’s file manager.

**Development Order (as requested):**
1. macOS (primary development platform)
2. Windows
3. Linux GNOME (Nautilus)
4. Linux KDE (Dolphin)

---

### 1. High-Level Architecture

```
┌─────────────────────────────────────────────────────────────┐
│                    Platform Extensions Layer                │
│  (macOS Finder Sync / Services, Windows Shell Ext,         │
│   Nautilus Python/C, Dolphin Plugin)                        │
└──────────────────────────┬──────────────────────────────────┘
                           │ IPC / CLI / Shared Library
┌──────────────────────────▼──────────────────────────────────┐
│                     Core Application                        │
│  ┌──────────────┐  ┌──────────────┐  ┌──────────────────┐  │
│  │  UI Layer    │  │  Domain      │  │  Platform        │  │
│  │  (Qt Widgets)│  │  Services    │  │  Abstraction     │  │
│  └──────┬───────┘  └──────┬───────┘  └────────┬─────────┘  │
│         │                 │                    │            │
│  ┌──────▼─────────────────▼────────────────────▼─────────┐  │
│  │              ZIP Engine (libzip / minizip-ng)         │  │
│  └───────────────────────────────────────────────────────┘  │
└─────────────────────────────────────────────────────────────┘
```

**Key Principles:**
- Single codebase for the core application.
- Platform-specific code isolated behind abstraction interfaces.
- Extensions are thin clients that talk to the core via well-defined interfaces (CLI first, then local socket/IPC, then shared library where beneficial).
- Prefer composition over inheritance.
- All long-running work (compress/extract) happens off the UI thread.

---

### 2. Core Modules & Responsibilities

#### 2.1 ZIP Engine (`src/engine/`)
- **Primary library:** `libzip` (or `minizip-ng` + `zlib-ng` if higher performance or more features are needed).
- Responsibilities:
  - Open / create / close archives
  - List entries (with streaming support for large archives)
  - Extract (full, selected, to memory)
  - Add / update / delete entries
  - Password / encryption support (AES)
  - Progress reporting via callbacks
  - Error model that is platform-agnostic
- Design: Pure C++ class `ZipArchive` with RAII. No Qt types inside the engine if possible (keeps it testable and reusable by extensions).

#### 2.2 Domain / Application Services (`src/core/`)
- `ArchiveService` – high-level operations (open, extract, compress folder, etc.)
- `JobManager` – queue + cancelable background jobs (QThreadPool or custom)
- `Settings` – QSettings wrapper with typed accessors
- `RecentFiles` / history
- `Validation` (path safety, zip-slip protection, etc.)

#### 2.3 UI Layer (`src/ui/`)
- Main window: archive browser (QTreeView or QTableView + custom model)
- Extract / Compress dialogs
- Progress dialogs / status bar
- Preferences
- Drag-and-drop support
- Native file dialogs via `QFileDialog`
- Use Qt’s platform theme as much as possible (`QApplication::setStyle`, system palette)

#### 2.4 Platform Abstraction (`src/platform/`)
```cpp
class IPlatformServices {
public:
    virtual ~IPlatformServices() = default;
    virtual QString defaultExtractPath() const = 0;
    virtual void revealInFileManager(const QString& path) = 0;
    virtual void addToRecentDocuments(const QString& path) = 0;
    // future: notifications, dark mode detection helpers, etc.
};
```
Concrete implementations:
- `MacPlatformServices`
- `WindowsPlatformServices`
- `LinuxPlatformServices` (with GNOME/KDE specializations if needed)

#### 2.5 Extension Interface (`src/extension-api/` or separate library)
Two tiers:
1. **CLI interface** (first priority – easiest for all platforms)
   ```
   zipforge --extract archive.zip --to /path --files file1 file2
   zipforge --compress /folder --out archive.zip --level 6
   zipforge --list archive.zip --json
   ```
2. **Local IPC** (Unix domain socket / named pipe) or shared library later for richer interaction (progress, cancellation, live listing).

---

### 3. Project Structure (Recommended)

```
ZipForge/
├── CMakeLists.txt                 # Top-level, Qt6, C++20
├── cmake/                         # Helper modules
├── src/
│   ├── main.cpp
│   ├── app/                       # QApplication setup, single-instance
│   ├── engine/                    # Pure ZIP logic
│   ├── core/                      # Services, jobs, settings
│   ├── ui/                        # All widgets, models, dialogs
│   ├── platform/                  # IPlatformServices + implementations
│   └── util/
├── extensions/
│   ├── macos/                     # Finder Sync / Services / Quick Actions
│   ├── windows/                   # Shell extension (COM)
│   ├── nautilus/                  # Python or C extension
│   └── dolphin/                   # KDE plugin
├── tests/
├── resources/                     # Icons, translations, qrc
└── docs/
    └── architecture.md            # This document lives here
```

Use CMake presets for different platforms and configurations.

---

### 4. Development Phases

#### Phase 0 – Foundation (macOS first)
- CMake + Qt6 project that builds and runs on macOS.
- Basic main window + empty archive browser.
- Integrate libzip and implement open / list / extract single file.
- Background job system with progress signals.
- Platform services stub for macOS (reveal in Finder, etc.).
- CLI entry point that can perform extract/compress without UI.

**Exit criteria:** Can open a ZIP, list contents, extract selected files, and do the same via CLI.

#### Phase 1 – Core macOS Application
- Full archive browser (tree + details view).
- Create new archive from files/folders (drag-drop + dialogs).
- Password support.
- Recent files, settings, basic preferences.
- Native macOS menu bar, dock icon, dark mode support.
- Code signing + notarization pipeline (even if just for local testing).

#### Phase 2 – Windows Port
- Get the same core application building and looking decent on Windows.
- Windows-specific platform services (Explorer reveal, etc.).
- Installer (Qt Installer Framework or WiX / Inno Setup).
- Begin shell extension research (context menu “Extract with ZipForge”, “Compress to ZipForge”).

#### Phase 3 – Linux GNOME (Nautilus)
- Native RPM/DEB builds for Fedora, Debian and Ubuntu. AppImage and Flatpak are
  not used because GNOME Files and Sushi load plugins from host directories.
- D-Bus single-instance action transport (`org.bitsquash.BitSquash`) shared by
  the CLI, desktop file and extensions.
- Nautilus extension (Python `nautilus-python` MenuProvider first; C later if
  tighter integration is needed).
- Sushi 51+ read-only archive preview plugin calling `bitsquash list --json`.
- Context menu actions that call the CLI or D-Bus/AppLink IPC.
- See "Linux / GNOME implementation" below for the concrete design.

#### Phase 4 – Linux KDE (Dolphin) — planned
- Optional KDE subpackage with a Dolphin plugin (`KAbstractFileItemActionPlugin`,
  C++ / KF6) using the same D-Bus/AppLink transport and state JSON.
- Ensure the application respects KDE theming, tray and default-app settings.
- See "Planned KDE Plasma / Dolphin phase" below.

#### Phase 5 – Deepening Integrations & Polish
- Richer IPC (progress feedback from extensions into the main app or status notifications).
- Shared library option for extensions that need in-process performance.
- Advanced features (multi-volume, repair, etc.) as needed.
- Automated testing matrix, CI for all four targets.

---

### 5. Key Technical Decisions

| Area                  | Decision                          | Rationale |
|-----------------------|-----------------------------------|-----------|
| GUI toolkit           | Qt 6 Widgets (not Quick first)   | Better native feel + mature models/views for file browsers |
| ZIP library           | libzip (primary)                 | Clean API, good maintenance, solid Unicode/encryption |
| Threading             | QThreadPool + QFuture / signals  | Qt-native, cancelable |
| Settings              | QSettings                        | Simple and sufficient |
| Single instance       | QtSingleApplication or custom    | Prevent multiple conflicting instances |
| Logging               | spdlog or Qt’s logging           | Structured logs for debugging extensions |
| Error handling        | Expected-style or custom Result  | Avoid exception-heavy code in engine |
| Build system          | CMake 3.21+ + Qt6                | Standard for modern Qt |
| Packaging (early)     | macOS: .app + notarization<br>Windows: simple installer<br>Linux: native RPM/DEB | Distro packages install host desktop plugins |

---

### 6. Extension Strategy (Detailed)

**macOS (start here)**
- Primary: Services menu + Quick Actions (Automator or Shortcuts) that call the CLI.
- Secondary: Finder Sync extension (appears in toolbar / contextual) if deeper integration is desired.
- Use `NSWorkspace` / AppleScript bridge only when necessary; prefer CLI for simplicity in v1.

**Windows**
- Classic context menu handler (`IContextMenu`) + modern `IExplorerCommand` for Windows 11.
- Prefer out-of-process if possible, but many shell extensions are in-process. Keep the extension thin and forward work to the main app or a helper service.

**Nautilus**
- Start with Python extension (`nautilus-python`) that adds context menu items and calls the CLI. Fastest path.
- Later: C extension if needed for richer UI or performance.

**Dolphin**
- KF6-based plugin. Can embed more Qt widgets if desired.

**Common rule for all extensions:**  
Never put heavy ZIP logic in the extension. Always call into the core (CLI → later IPC/shared lib).

---

### 7. Testing & Quality Strategy

- Unit tests for the ZIP engine (Catch2 or GoogleTest).
- Integration tests that create real archives and verify extraction.
- UI tests later with Squish or manual checklists per platform.
- Continuous integration: GitHub Actions / similar with macOS, Windows, and Linux runners.
- Manual test matrix document that the AI harness (and humans) can follow for each platform.

---

### 8. Risks & Mitigations

| Risk | Mitigation |
|------|------------|
| Shell extension complexity & stability | Keep extensions extremely thin; prefer CLI first |
| Code signing / notarization friction on macOS | Budget time early; automate as much as possible |
| Different path encoding / Unicode issues | Use Qt’s QString + explicit UTF-8 handling in libzip |
| Large archive performance | Streaming APIs, progress cancellation, memory limits |
| Theme / native look inconsistencies | Rely on Qt’s native styles + platform services for reveal/open |

---

### 9. Deliverables for the AI Harness

When handing this to an AI coding harness, provide:

1. This architecture document.
2. Desired first milestone (e.g., “Phase 0 complete on macOS”).
3. Coding standards (C++20, clang-format style, naming conventions).
4. Preferred libraries (exact versions of Qt, libzip, etc.).
5. Constraint: “Do not implement Windows/Linux extensions until the macOS core is solid and the CLI interface is stable.”

---

**Recommended first concrete task for the harness:**

> Create a CMake-based Qt 6 Widgets project that builds on macOS, opens a ZIP file using libzip, displays the list of entries in a QTreeView, and can extract a selected file to a chosen directory. Include a basic CLI mode that can perform the same extract operation. No extensions yet.

This plan is intentionally progressive and keeps the expensive platform-specific work (especially shell extensions) until the shared core is proven.
### macOS release update feed

Set the optional CMake value `BITSQUASH_RELEASE_FEED` to the HTTPS URL of the project's release feed. Users can override this URL in General settings. The JSON response contains a `version` string and an HTTPS `releaseUrl`. It may also contain `releaseNotes` and a `prerelease` Boolean. BitSquash shows the release notes and opens the release page when requested.

### Linux / GNOME implementation

The Linux target supports GNOME on Fedora, Debian and Ubuntu using native RPM
and DEB packages. AppImage and Flatpak are deliberately not produced because
GNOME Files (Nautilus) and Sushi load plugins from host-owned directories that
a self-contained bundle cannot populate.

- **App and CLI:** the GUI binary is `bitsquash-gui`; the CLI remains
  `bitsquash`. CMake Linux presets are `linux-debug` / `linux-release`.
- **Platform layer:** `DesktopServicesLinux.cpp` uses
  `org.freedesktop.FileManager1.ShowItems` for reveal, `xdg-mime` for default
  archive types and `QDesktopServices` for opens. `PasswordVaultLinux.cpp`
  stores an AEAD-encrypted vault (AES-256-GCM, PBKDF2-HMAC-SHA256) under the
  app data directory with the same master-password, idle-lock, change-password
  and reset behavior as macOS/Windows.
- **Single instance and actions:** `LinuxIntegration.cpp` owns the session bus
  name `org.bitsquash.BitSquash`. `Action(action, files, items, preset, place,
  trusted)` and `Activate()` are delivered to the running window; a second
  launch forwards its request and exits. Desktop file `%U` arguments,
  `--bitsquash-action <action> [--preset ID] [--to here|desktop] -- paths` and
  `bitsquash://` links are parsed by `parseLinuxArguments()`. The existing
  `AppLink` trust rules remain for external links.
- **Extension state:** `publishPresets()` writes
  `$XDG_CONFIG_HOME/BitSquash/nautilus.json` (alongside `BitSquash.conf`) with
  menu level, save/extract presets, archive extensions/MIME types and the GUI
  path. The JSON is written atomically with `QSaveFile` and updated whenever
  presets or the right-click menu setting change.
- **GNOME Files plugin:** `extensions/nautilus/bitsquash-nautilus.py` is a
  `nautilus-python` `MenuProvider` installed in
  `$(datadir)/nautilus-python/extensions`. It only shows actions for local
  `file://` selections and invokes `bitsquash-gui --bitsquash-action ...`.
  Basic menus cover Open, Compress, Extract and Extract Here; advanced menus add
  presets, Extract to Desktop, Test and Checksums. Tests use fake Nautilus
  objects plus a headless introspection smoke test.
- **Sushi preview:** `extensions/sushi/bitsquash-sushi.js` is installed in
  `/usr/lib/sushi/plugins-1` (Sushi 51 hard-codes that host path). It uses the
  stable `plugin-api-1.js` `Renderer` interface, runs `bitsquash list --json`
  asynchronously, and displays archive contents like the Windows Explorer and
  Finder previews: images via `Gtk.Picture`/`Gdk.Texture`, plain text in a
  read-only `Gtk.TextView`, and PDFs via PapersView, with Previous/Play/Next
  controls, a 4-second slideshow, and the archive file list below. It extracts
  only one selected entry at a time to a temporary folder using
  `bitsquash extract --files ENTRY --flat`, limits previews to 50 MB per file
  and 256 KB of text, and degrades to a status page for encrypted/damaged
  archives. It never modifies the archive or prompts for passwords.
- **Packaging:** `packaging/linux/fedora/bitsquash.spec` defines the Fedora
  `bitsquash` and `bitsquash-gnome` packages; `debian/` provides the standard
  Debian/Ubuntu packaging split into `bitsquash` (arch any, including the Sushi
  plugin) and `bitsquash-gnome` (arch all, Nautilus extension).
  `packaging/linux/build_rpm.sh` and `packaging/linux/build_deb.py` build
  artifacts in clean directories for CI/local use. Runtime `7zip`/`p7zip-full`
  provides the 7-Zip helper (`sevenZipExecutable()` accepts `7zz` or `7z`).
- **Unsupported on Linux v1:** DMG creation/browsing (macOS `hdiutil`), Finder
  tags/Spotlight indexing, AppleScript/Shortcuts and quarantine xattrs. DMG
  entries are hidden/return the existing platform error; other archive formats
  use libzip/libarchive/7-Zip normally.

### Planned KDE Plasma / Dolphin phase

The Linux platform layer, D-Bus action interface and extension state JSON are
desktop-neutral. A future KDE implementation should be an additive optional
subpackage (`bitsquash-dolphin`/`bitsquash-kde`) rather than a new core
dependency:

- `extensions/dolphin/`: C++ plugin subclassing
  `KAbstractFileItemActionPlugin` (KF6::KIOWidgets/KF6::KIOCore), built with
  `kcoreaddons_add_plugin(... INSTALL_NAMESPACE "kf6/kfileitemaction")` and
  metadata service type `KFileItemAction/Plugin`. It exposes the same actions,
  selection rules and menu levels as the Nautilus extension and invokes the
  same `bitsquash-gui --bitsquash-action ...` / D-Bus transport.
- Platform adapter: KDE-specific labels and default-app settings, using Qt's
  KDE palette and StatusNotifierItem tray support; the Linux vault, clipboard,
  single-instance service and AppLink parsing remain shared.
- Preview: evaluate KIO/KF6 preview/thumbnail APIs separately; start with a
  context-menu "Preview in BitSquash" action rather than committing to a
  native Dolphin preview plugin.
- Packaging: separate RPM/DEB subpackage depending on KF6 KIO and Dolphin, so
  GNOME installations do not pull in KDE libraries. Validate with Plasma 6 /
  KF6 6.23+ on Wayland and X11.
