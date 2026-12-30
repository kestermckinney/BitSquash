# BitSquash Windows port and Explorer integration

Target a signed, direct-download Windows 11 x64 release. Ship the desktop app and console CLI first in internal builds, then add Explorer commands and a preview pane handler. Treat Windows Arm64 as a separate release milestone requiring native Qt, helper binaries, and shell components. Windows 10 support would need its own support decision and test matrix.

## 1. Establish a Windows build

- Add MSVC x64 CMake configure, build, and test presets alongside the macOS presets. Select a Qt 6 kit with Widgets, Concurrent, Test, WebEngineWidgets, WebChannel, Pdf, and Network. Resolve the required Iconv dependency and build the archive libraries under the same toolchain. Add a Windows CI job and retain the macOS build and tests.
- Give the GUI and CLI distinct Windows output names. The existing `BitSquash` and `bitsquash` outputs land in the same bin directory and collide on a default Windows filesystem. Use `BitSquash.exe` for the GUI and `bitsquash-cli.exe` for the console, with separate entry points and Windows icons and version resources.
- Audit POSIX calls in ArchiveReader, ArchiveVolumes, BrotliStream, and ExtractionWriter. Add small platform implementations where needed, preserving native Unicode paths and safe temporary-file publication. Check the pinned Windows 7-Zip console tool and existing helper discovery, then stage a verified copy if needed for format parity.
- Gate completion on a clean Windows build and the engine, CLI, and UI suites. Add cases for Unicode, long and UNC paths, case-only collisions, reserved device names, trailing spaces and dots, alternate data streams, reparse points, locked output files, and failed replacement. Verify archive extraction stays inside its destination and preserves existing files when publication fails.

## 2. Make the desktop app Windows-native

- Extend the desktop services interface for Explorer reveal and selection, native open and share behavior where useful, and Windows standard folders. Review GUI startup, menus, keyboard shortcuts, drag and drop, dark mode, DPI scaling, and online update links.
- Use the same preset IDs and operation rules across the GUI, CLI, and Explorer. Add Windows preferences for Explorer actions, with labels and help suited to Windows. Implement a Windows password vault behind the existing interface with OS-backed credential protection and preserve the vault's lock and unlock behavior. Until it is ready, expose manual archive password entry and hide unavailable vault controls.
- Verify app workflows on Windows before implementing Explorer handlers. Cover open, create, edit, extract, test, checksums, password prompts, presets, and queue progress. Baseline the corresponding macOS workflows and existing CLI behavior before changing shared code.

## 3. Add File Explorer commands

Use Finder.mm and the app-link handlers as the behavioral reference. Keep a shared action model for eligibility and preset IDs, and reuse the existing GUI job handlers for operations that need dialogs, progress, passwords, or conflict decisions.

| Selection | Explorer actions |
| --- | --- |
| Supported archives | Open in BitSquash, Extract…, Extract Here, Extract to Desktop, Extract With preset, Test Archive, Collect Checksums |
| Files and folders | Compress…, Compress With preset, Collect Checksums where supported |
| Multiple or mixed items | Show eligible actions for the selection as a whole. Match Finder behavior where applicable and specify expected handling for mixed selections in tests. |

- Register archive types for **Open with** and let users choose their default. For the Windows 11 modern menu, implement `IExplorerCommand` and use a signed sparse package to give the installed Win32 app package identity. Prototype package registration and submenu rendering in a clean VM before committing to the installer design. For the classic **Show more options** menu, use registry verbs where sufficient and a thin `IContextMenu` handler where dynamic presets or selection handling require it. Test for duplicate entries. [Microsoft Explorer integration](https://learn.microsoft.com/en-us/windows/apps/desktop/modernize/integrate-packaged-app-with-file-explorer)
- Keep shell components in `extensions/windows/`. Read selection metadata and cached preset summaries quickly. Dispatch invocations asynchronously to the installed GUI or a small launcher. Keep Qt, archive parsing, network access, and archive operations out of menu callbacks. [IExplorerCommand reference](https://learn.microsoft.com/en-us/windows/win32/api/shobjidl_core/nn-shobjidl_core-iexplorercommand)
- Define and test the Windows launch contract before registering verbs. Pass native paths and action data to a known executable using structured arguments or a bounded request file for large selections. Validate action and preset IDs and handle unsupported virtual items explicitly. Preserve the existing macOS app-link format and CLI interface. Route Explorer actions to the app queue and show missing presets, launch errors, and operation failures through BitSquash.

## 4. Add the Quick Look counterpart

Implement a read-only archive listing in the Explorer Preview pane using `IPreviewHandler` and `IInitializeWithStream`. Keep the handler in the low-integrity preview host and do bounded listing work through an isolated helper or a compatible stream-reading component outside Explorer. Prototype stream handoff under that integrity level before committing to the design. Support cancellation when selection changes, and show concise messages for encrypted, unreadable, and unsupported archives. Test registration against Windows’ built-in archive handling and restore prior preview associations on uninstall where BitSquash still owns the registration. Finder toolbar, Shortcuts, and Share integrations have separate Windows UX and can follow after context menus and previews ship. [Microsoft preview handler guidance](https://learn.microsoft.com/en-us/windows/win32/shell/preview-handlers)

## 5. Package and verify the release

- Follow Project Notes' Windows packaging layout and workflow. Use NSIS Modern UI in `packaging/windows/setupscript.nsi` and a `packaging/windows/build_installer.bat` entry point that initializes the MSVC x64 environment, runs the CMake `deploy` target, then calls `makensis` with a staged-deployment flag. Let release CI pass the build configuration explicitly and use the same staging and NSIS steps. Reference `../ProjectNotes/packaging/windows/` and `../ProjectNotes/.github/workflows/release.yml`.
- Produce `BitSquash-<version>-Windows-x64-Setup.exe` for direct download. Use Project Notes' per-user, non-elevated setup conventions with `%LOCALAPPDATA%\Programs\BitSquash`, HKCU install and uninstall entries, Start Menu and desktop shortcuts, and a registered silent uninstall command. Follow its welcome, license, progress, and finish flow with BitSquash branding. Verify the silent uninstall entry points to the uninstaller actually written by NSIS.
- Have the CMake deploy target stage the GUI, CLI, Qt and WebEngine runtime via `windeployqt`, archive dependencies, and Explorer components. Sign the installer, shipped executables and shell components, and sparse identity package. Provide an Explorer integration option and verify that per-user package registration and any runtime prerequisites work within the non-elevated setup. Keep registrations and files consistent through failed installs, updates, repair, and uninstall. [Qt deployment guide](https://doc.qt.io/qt-6/windows-deployment.html)
- Exercise clean install, upgrade, and uninstall on Windows 11 without a Qt SDK, including standard-user operation and Explorer with the extension loaded. Verify modern and classic menu placement, multi-selection, stale presets, preview cancellation, file associations and user defaults, and signed package activation. Run the macOS regression suite before release.
- Document Windows builds and installer steps in README.md and packaging/RELEASING.md, update help/index.html and its screenshots for Windows-facing workflows, and add notices for newly bundled software.

The first implementation milestone is a native Windows CI build with distinct GUI and CLI executables and passing archive I/O tests. Follow with the desktop installer, Explorer command registration, and the preview handler. This order gives each shell integration a working installed app to call and lets the preview prototype proceed independently of command registration.
