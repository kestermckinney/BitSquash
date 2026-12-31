# SPDX-License-Identifier: GPL-3.0-or-later
# BitSquash integration for GNOME Files (Nautilus).
#
# This file is both a Nautilus Python extension and a small, importable module
# for tests. It uses the public MenuProvider API (libnautilus-extension 4.x/4.1)
# and never parses or extracts archives itself: every action is sent to the
# BitSquash application through its command-line/D-Bus single-instance bridge.

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
from dataclasses import dataclass
from typing import Any, Iterable, Sequence
from urllib.parse import unquote, urlparse
from urllib.request import url2pathname

try:
    import gi

    try:
        gi.require_version("Nautilus", "4.1")
    except ValueError:
        gi.require_version("Nautilus", "4.0")
    from gi.repository import GObject, Nautilus
except (ImportError, ValueError):
    GObject = None
    Nautilus = None


DEFAULT_ARCHIVE_EXTENSIONS = (
    "zip", "zipx", "7z", "rar", "tar", "gz", "tgz", "bz2", "tbz", "tbz2",
    "xz", "txz", "zst", "tzst", "br", "tbr", "cpio", "cpgz", "xar", "iso",
    "cab", "lha", "lzh", "deb", "rpm", "epub", "jar", "war", "ear", "cbz",
    "cbr", "001", "sit", "sitx", "arj", "chm", "pkg",
)

DEFAULT_NEVER_TREAT = (
    "docx", "xlsx", "pptx", "pages", "numbers", "key", "pdf",
)

DEFAULT_ARCHIVE_MIME_TYPES = (
    "application/zip", "application/x-zip-compressed", "application/x-7z-compressed",
    "application/x-rar", "application/vnd.rar", "application/x-rar-compressed",
    "application/x-tar", "application/gzip", "application/x-gzip", "application/x-bzip",
    "application/x-bzip2", "application/x-xz", "application/zstd", "application/x-zstd",
    "application/x-compress", "application/x-cpio", "application/x-xar",
    "application/x-iso9660-image", "application/x-cd-image", "application/vnd.ms-cab-compressed",
    "application/x-deb", "application/vnd.debian.binary-package", "application/x-rpm",
    "application/epub+zip", "application/java-archive", "application/x-java-archive",
    "application/vnd.comicbook+zip", "application/x-cbz", "application/x-cbr",
)

DEFAULT_SAVE_PRESETS = (
    {"id": "builtin-0", "name": "Zip for anyone"},
    {"id": "builtin-1", "name": "Encrypted 7z"},
    {"id": "builtin-2", "name": "Split for upload"},
    {"id": "builtin-3", "name": "One zip per item"},
    {"id": "builtin-4", "name": "Small backup"},
)

DEFAULT_EXTRACT_PRESETS = (
    {"id": "builtin-0", "name": "Unpack and tidy"},
    {"id": "builtin-1", "name": "Unpack and trash archive"},
    {"id": "builtin-2", "name": "Install app"},
    {"id": "builtin-3", "name": "Flat to Desktop"},
)


def config_path() -> str:
    config_home = os.environ.get("XDG_CONFIG_HOME") or os.path.join(
        os.path.expanduser("~"), ".config"
    )
    return os.path.join(config_home, "BitSquash", "nautilus.json")


def _clean_presets(value: Any, fallback: Sequence[dict[str, str]]) -> list[dict[str, str]]:
    if not isinstance(value, list):
        return [dict(item) for item in fallback]
    result: list[dict[str, str]] = []
    for item in value:
        if not isinstance(item, dict):
            continue
        ident = item.get("id")
        name = item.get("name")
        if isinstance(ident, str) and ident and isinstance(name, str) and name:
            result.append({"id": ident, "name": name})
    return result


def load_state(path: str | None = None) -> dict[str, Any]:
    default = {
        "version": 1,
        "menuLevel": 1,
        "savePresets": [dict(item) for item in DEFAULT_SAVE_PRESETS],
        "extractPresets": [dict(item) for item in DEFAULT_EXTRACT_PRESETS],
        "gui": "bitsquash-gui",
        "archiveExtensions": list(DEFAULT_ARCHIVE_EXTENSIONS),
        "neverTreatAsArchives": list(DEFAULT_NEVER_TREAT),
        "archiveMimeTypes": list(DEFAULT_ARCHIVE_MIME_TYPES),
    }
    target = path or config_path()
    try:
        with open(target, "r", encoding="utf-8") as handle:
            data = json.load(handle)
    except (OSError, ValueError, TypeError):
        return default
    if not isinstance(data, dict):
        return default
    state = dict(default)
    try:
        state["menuLevel"] = max(0, min(2, int(data.get("menuLevel", 1))))
    except (TypeError, ValueError):
        pass
    state["savePresets"] = _clean_presets(data.get("savePresets"), DEFAULT_SAVE_PRESETS)
    state["extractPresets"] = _clean_presets(data.get("extractPresets"), DEFAULT_EXTRACT_PRESETS)
    if isinstance(data.get("gui"), str) and data["gui"]:
        state["gui"] = data["gui"]

    def string_list(key: str, fallback: Sequence[str]) -> list[str]:
        value = data.get(key)
        if isinstance(value, list):
            cleaned = [item.strip().lower() for item in value if isinstance(item, str) and item.strip()]
            if cleaned:
                return cleaned
        return [item.lower() for item in fallback]

    state["archiveExtensions"] = string_list("archiveExtensions", DEFAULT_ARCHIVE_EXTENSIONS)
    state["neverTreatAsArchives"] = string_list("neverTreatAsArchives", DEFAULT_NEVER_TREAT)
    state["archiveMimeTypes"] = string_list("archiveMimeTypes", DEFAULT_ARCHIVE_MIME_TYPES)
    return state


def file_info_uri(file_info: Any) -> str | None:
    try:
        uri = file_info.get_uri()
    except Exception:
        return None
    if isinstance(uri, str) and uri:
        return uri
    get_location = getattr(file_info, "get_location", None)
    if callable(get_location):
        try:
            location = get_location()
            return location.get_uri() if location is not None else None
        except Exception:
            return None
    return None


def file_info_path(file_info: Any) -> str | None:
    uri = file_info_uri(file_info)
    if not uri:
        return None
    parsed = urlparse(uri)
    if parsed.scheme != "file" or parsed.netloc not in ("", "localhost"):
        return None
    path = url2pathname(unquote(parsed.path))
    if not path.startswith("/"):
        return None
    return path


def file_info_name(file_info: Any, path: str | None = None) -> str:
    try:
        name = file_info.get_name()
        if isinstance(name, str) and name:
            return name
    except Exception:
        pass
    return os.path.basename(path) if path else ""


def file_info_is_directory(file_info: Any) -> bool:
    checker = getattr(file_info, "is_directory", None)
    if callable(checker):
        try:
            return bool(checker())
        except Exception:
            return False
    return False


def _is_mime_type(file_info: Any, mime: str) -> bool:
    checker = getattr(file_info, "is_mime_type", None)
    if not callable(checker):
        return False
    try:
        return bool(checker(mime))
    except Exception:
        return False


def extension_for(name: str) -> str:
    lower = name.lower()
    if lower.endswith(".tar.gz"):
        return "gz"
    if "." not in lower or lower.startswith(".") and lower.count(".") == 1:
        return ""
    return lower.rsplit(".", 1)[-1]


def is_archive(file_info: Any, state: dict[str, Any]) -> bool:
    path = file_info_path(file_info)
    if path is None or file_info_is_directory(file_info):
        return False
    name = os.path.basename(path)
    for mime in state.get("archiveMimeTypes", []):
        if _is_mime_type(file_info, mime):
            return True
    extension = extension_for(name)
    if not extension:
        return False
    if extension in state.get("neverTreatAsArchives", []):
        return False
    return extension in state.get("archiveExtensions", [])


@dataclass(frozen=True)
class ActionSpec:
    ident: str
    label: str
    tip: str
    action: str
    paths: tuple[str, ...]
    preset: str | None = None
    place: str | None = None


@dataclass(frozen=True)
class MenuSpec:
    ident: str
    label: str
    tip: str
    action: ActionSpec | None = None
    children: tuple["MenuSpec", ...] = ()


def _local_selection(files: Iterable[Any]) -> list[tuple[Any, str]]:
    result: list[tuple[Any, str]] = []
    for file_info in files:
        path = file_info_path(file_info)
        if path is None:
            return []
        result.append((file_info, path))
    return result


def build_file_menu(files: Iterable[Any], state: dict[str, Any]) -> list[MenuSpec]:
    local = _local_selection(files)
    if not local:
        return []
    level = int(state.get("menuLevel", 1))
    if level <= 0:
        return []
    paths = tuple(path for _, path in local)
    archives = [is_archive(file_info, state) for file_info, _ in local]
    all_archives = bool(archives) and all(archives)
    advanced = level >= 2
    result: list[MenuSpec] = []

    def add(ident: str, label: str, tip: str, action: str, **kwargs: Any) -> None:
        result.append(MenuSpec(
            ident=ident, label=label, tip=tip,
            action=ActionSpec(ident, label, tip, action, paths, **kwargs),
        ))

    if all_archives and len(paths) == 1:
        add("Open", "Open in BitSquash", "Open this archive in BitSquash", "open")
    add("Compress", "Compress with BitSquash…", "Create an archive from the selected items", "compress")
    if advanced and state.get("savePresets"):
        result.append(MenuSpec(
            ident="CompressPresets", label="Compress with Preset",
            tip="Compress with one of your saved settings",
            children=tuple(
                MenuSpec(
                    ident="CompressPreset_" + str(index),
                    label=preset["name"],
                    tip="Compress with the “%s” preset" % preset["name"],
                    action=ActionSpec(
                        "CompressPreset_" + str(index), preset["name"],
                        "Compress with the “%s” preset" % preset["name"],
                        "compress", paths, preset=preset["id"],
                    ),
                )
                for index, preset in enumerate(state["savePresets"])
            ),
        ))
    if all_archives:
        add("Extract", "Extract with BitSquash…", "Choose where and how to extract", "extract")
        add("ExtractHere", "Extract Here", "Extract next to the archive", "extract-here")
        if advanced:
            add("ExtractDesktop", "Extract to Desktop", "Extract into your Desktop folder", "extract-desktop")
            if state.get("extractPresets"):
                result.append(MenuSpec(
                    ident="ExtractPresets", label="Extract with Preset",
                    tip="Extract with one of your saved settings",
                    children=tuple(
                        MenuSpec(
                            ident="ExtractPreset_" + str(index),
                            label=preset["name"],
                            tip="Extract with the “%s” preset" % preset["name"],
                            action=ActionSpec(
                                "ExtractPreset_" + str(index), preset["name"],
                                "Extract with the “%s” preset" % preset["name"],
                                "extract", paths, preset=preset["id"],
                            ),
                        )
                        for index, preset in enumerate(state["extractPresets"])
                    ),
                ))
            add("Test", "Test Archive" if len(paths) == 1 else "Test Archives",
                "Check the archive for errors", "test")
    if advanced:
        add("Checksums", "Collect Checksums", "Calculate checksums of the selected files", "checksums")
    return result


def build_background_menu(current_folder: Any, state: dict[str, Any]) -> list[MenuSpec]:
    path = file_info_path(current_folder)
    if path is None or int(state.get("menuLevel", 1)) <= 0:
        return []
    return [
        MenuSpec(
            ident="CompressFolder", label="Compress this Folder with BitSquash…",
            tip="Create an archive from the current folder",
            action=ActionSpec("CompressFolder", "Compress this Folder with BitSquash…",
                              "Create an archive from the current folder", "compress", (path,)),
        )
    ]


def resolve_gui(state: dict[str, Any]) -> str | None:
    configured = state.get("gui")
    candidates: list[str] = []
    if isinstance(configured, str) and configured:
        candidates.append(configured)
    for name in ("bitsquash-gui", "/usr/bin/bitsquash-gui", "/usr/local/bin/bitsquash-gui"):
        candidates.append(name)
    for candidate in candidates:
        if os.path.isabs(candidate):
            if os.path.isfile(candidate) and os.access(candidate, os.X_OK):
                return candidate
        else:
            found = shutil.which(candidate)
            if found:
                return found
    return None


def action_argv(gui: str, action: ActionSpec) -> list[str]:
    argv = [gui, "--bitsquash-action", action.action]
    if action.preset:
        argv.extend(["--preset", action.preset])
    if action.place:
        argv.extend(["--to", action.place])
    argv.append("--")
    argv.extend(action.paths)
    return argv


def launch_action(action: ActionSpec, state: dict[str, Any] | None = None) -> bool:
    state = state if state is not None else load_state()
    gui = resolve_gui(state)
    if not gui:
        return False
    try:
        subprocess.Popen(
            action_argv(gui, action),
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
            close_fds=True,
        )
        return True
    except OSError:
        return False


if Nautilus is not None and GObject is not None:
    class BitsquashMenuProvider(GObject.GObject, Nautilus.MenuProvider):
        def __init__(self) -> None:
            super().__init__()

        def _make_item(self, spec: MenuSpec) -> Any:
            item = Nautilus.MenuItem(
                name="BitSquashNautilus::" + spec.ident,
                label=spec.label,
                tip=spec.tip,
            )
            if spec.children:
                submenu = Nautilus.Menu()
                for child in spec.children:
                    submenu.append_item(self._make_item(child))
                item.set_submenu(submenu)
            elif spec.action is not None:
                item.connect("activate", self._on_activate, spec.action)
            return item

        def _on_activate(self, _menu: Any, action: ActionSpec) -> None:
            launch_action(action)

        def _items(self, specs: Iterable[MenuSpec]) -> list[Any]:
            return [self._make_item(spec) for spec in specs]

        def _grouped_items(self, specs: Iterable[MenuSpec]) -> list[Any]:
            items = self._items(specs)
            if not items:
                return []
            parent = Nautilus.MenuItem(
                name="BitSquashNautilus::Menu",
                label="BitSquash",
                tip="BitSquash archive actions",
            )
            submenu = Nautilus.Menu()
            for item in items:
                submenu.append_item(item)
            parent.set_submenu(submenu)
            return [parent]

        def get_file_items(self, files: Iterable[Any]) -> list[Any]:
            return self._grouped_items(build_file_menu(files, load_state()))

        def get_background_items(self, current_folder: Any) -> list[Any]:
            return self._grouped_items(build_background_menu(current_folder, load_state()))


def main() -> int:
    # Keeps the module testable from a checkout without loading Nautilus.
    path = os.environ.get("BITSQUASH_NAUTILUS_TEST_FILE")
    state = load_state()
    if path:
        if not os.path.exists(path):
            return 2
        menu = build_file_menu([], state)
        print(json.dumps(menu, default=lambda value: value.__dict__, indent=2))
        return 0
    print(json.dumps(load_state(), indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
