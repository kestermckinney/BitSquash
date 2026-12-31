#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for extensions/nautilus/bitsquash-nautilus.py.

Run with: python3 tests/nautilus_extension_test.py
"""

import importlib.util
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[1]
MODULE_PATH = ROOT / "extensions" / "nautilus" / "bitsquash-nautilus.py"


def load_extension_module():
    spec = importlib.util.spec_from_file_location("bitsquash_nautilus", MODULE_PATH)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    # Dataclasses in Python 3.12 look their module up here while executing.
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


class FakeFileInfo:
    def __init__(self, path, is_dir=False, mime=None, name=None, uri=None):
        self.path = path
        self.is_dir = is_dir
        self.mime = mime
        self.name = name if name is not None else os.path.basename(path)
        self.uri = uri if uri is not None else Path(path).as_uri()

    def get_uri(self):
        return self.uri

    def get_name(self):
        return self.name

    def is_directory(self):
        return self.is_dir

    def is_mime_type(self, mime):
        return mime == self.mime


class NautilusExtensionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.mod = load_extension_module()

    def state(self, **overrides):
        state = self.mod.load_state(os.path.join(tempfile.gettempdir(), "does-not-exist.json"))
        state.update(overrides)
        return state

    def test_requires_local_files(self):
        files = [
            FakeFileInfo("/tmp/a.zip"),
            FakeFileInfo("/tmp/remote.zip", uri="sftp://server/tmp/remote.zip"),
        ]
        self.assertEqual(self.mod.build_file_menu(files, self.state()), [])
        self.assertEqual(self.mod.build_file_menu([files[1]], self.state()), [])
        self.assertEqual(self.mod.file_info_path(
            FakeFileInfo("/tmp/a.zip", uri="file://localhost/tmp/a.zip")), "/tmp/a.zip")
        self.assertEqual(self.mod.file_info_path(
            FakeFileInfo("/tmp/a.txt", name="a & b.zip")), "/tmp/a.txt")

    def test_archive_detection(self):
        state = self.state()
        self.assertTrue(self.mod.is_archive(FakeFileInfo("/tmp/a.zip"), state))
        self.assertTrue(self.mod.is_archive(FakeFileInfo("/tmp/a.tar.gz"), state))
        self.assertTrue(self.mod.is_archive(FakeFileInfo("/tmp/a.7z.001"), state))
        self.assertTrue(self.mod.is_archive(FakeFileInfo("/tmp/a.bin", mime="application/zip"), state))
        self.assertFalse(self.mod.is_archive(FakeFileInfo("/tmp/notes.txt"), state))
        self.assertFalse(self.mod.is_archive(FakeFileInfo("/tmp/report.docx"), state))
        self.assertFalse(self.mod.is_archive(FakeFileInfo("/tmp/folder.zip", is_dir=True), state))
        self.assertFalse(self.mod.is_archive(FakeFileInfo("/tmp/a.zip.bak"), state))

    def test_basic_menu_for_one_archive(self):
        state = self.state(menuLevel=1)
        menu = self.mod.build_file_menu([FakeFileInfo("/tmp/photos.zip")], state)
        self.assertEqual([item.ident for item in menu],
                         ["Open", "Compress", "Extract", "ExtractHere"])
        open_action = menu[0].action
        self.assertEqual(open_action.action, "open")
        self.assertEqual(open_action.paths, ("/tmp/photos.zip",))
        self.assertEqual(self.mod.action_argv("/usr/bin/bitsquash-gui", open_action),
                         ["/usr/bin/bitsquash-gui", "--bitsquash-action", "open",
                          "--", "/tmp/photos.zip"])

    def test_advanced_menu_includes_presets_and_checksums(self):
        state = self.state(menuLevel=2)
        menu = self.mod.build_file_menu([FakeFileInfo("/tmp/photos.zip")], state)
        ids = [item.ident for item in menu]
        self.assertEqual(ids, ["Open", "Compress", "CompressPresets", "Extract", "ExtractHere",
                               "ExtractDesktop", "ExtractPresets", "Test", "Checksums"])
        compress_presets = next(item for item in menu if item.ident == "CompressPresets")
        self.assertEqual(compress_presets.children[0].label, "Zip for anyone")
        self.assertEqual(compress_presets.children[0].action.preset, "builtin-0")
        extract_presets = next(item for item in menu if item.ident == "ExtractPresets")
        self.assertEqual(extract_presets.children[0].action.action, "extract")
        self.assertEqual(extract_presets.children[0].action.preset, "builtin-0")
        argv = self.mod.action_argv("/usr/bin/bitsquash-gui", extract_presets.children[0].action)
        self.assertEqual(argv, ["/usr/bin/bitsquash-gui", "--bitsquash-action", "extract",
                                "--preset", "builtin-0", "--", "/tmp/photos.zip"])
        test = next(item for item in menu if item.ident == "Test")
        self.assertEqual(test.action.action, "test")
        checksums = next(item for item in menu if item.ident == "Checksums")
        self.assertEqual(checksums.action.action, "checksums")

    def test_files_and_folders_only_offer_compress(self):
        state = self.state(menuLevel=1)
        files = [FakeFileInfo("/tmp/one.txt"), FakeFileInfo("/tmp/folder", is_dir=True)]
        menu = self.mod.build_file_menu(files, state)
        self.assertEqual([item.ident for item in menu], ["Compress"])
        self.assertEqual(menu[0].action.paths, ("/tmp/one.txt", "/tmp/folder"))

    def test_mixed_selection_does_not_offer_extract(self):
        state = self.state(menuLevel=2)
        files = [FakeFileInfo("/tmp/a.zip"), FakeFileInfo("/tmp/b.txt")]
        menu = self.mod.build_file_menu(files, state)
        ids = [item.ident for item in menu]
        self.assertNotIn("Open", ids)
        self.assertNotIn("Extract", ids)
        self.assertIn("Compress", ids)
        self.assertIn("Checksums", ids)

    def test_multiple_archives_disable_open_but_allow_test(self):
        state = self.state(menuLevel=2)
        menu = self.mod.build_file_menu([FakeFileInfo("/tmp/a.zip"), FakeFileInfo("/tmp/b.7z")], state)
        ids = [item.ident for item in menu]
        self.assertNotIn("Open", ids)
        self.assertIn("Extract", ids)
        test = next(item for item in menu if item.ident == "Test")
        self.assertEqual(test.label, "Test Archives")
        self.assertEqual(test.action.paths, ("/tmp/a.zip", "/tmp/b.7z"))

    def test_level_zero_hides_all_items(self):
        self.assertEqual(self.mod.build_file_menu([FakeFileInfo("/tmp/a.zip")], self.state(menuLevel=0)), [])
        folder = FakeFileInfo("/tmp/folder", is_dir=True)
        self.assertEqual(self.mod.build_background_menu(folder, self.state(menuLevel=0)), [])

    def test_background_menu_compresses_current_folder(self):
        state = self.state(menuLevel=1)
        folder = FakeFileInfo("/tmp/my folder", is_dir=True)
        menu = self.mod.build_background_menu(folder, state)
        self.assertEqual(len(menu), 1)
        self.assertEqual(menu[0].action.action, "compress")
        self.assertEqual(menu[0].action.paths, ("/tmp/my folder",))

    def test_load_state_reads_published_json(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "nautilus.json"
            path.write_text(json.dumps({
                "version": 1,
                "menuLevel": 2,
                "savePresets": [{"id": "custom-1", "name": "Mine"}],
                "extractPresets": [{"id": "extract-1", "name": "Tidy"}],
                "gui": "/opt/bitsquash/bin/bitsquash-gui",
                "archiveExtensions": ["zeta", "zip"],
                "neverTreatAsArchives": ["docx"],
                "archiveMimeTypes": ["application/zip"],
            }), encoding="utf-8")
            state = self.mod.load_state(str(path))
        self.assertEqual(state["menuLevel"], 2)
        self.assertEqual(state["savePresets"], [{"id": "custom-1", "name": "Mine"}])
        self.assertEqual(state["extractPresets"], [{"id": "extract-1", "name": "Tidy"}])
        self.assertEqual(state["gui"], "/opt/bitsquash/bin/bitsquash-gui")
        self.assertEqual(state["archiveExtensions"][:2], ["zeta", "zip"])
        self.assertEqual(state["neverTreatAsArchives"], ["docx"])
        self.assertTrue(self.mod.is_archive(FakeFileInfo("/tmp/a.zeta"), state))
        self.assertFalse(self.mod.is_archive(FakeFileInfo("/tmp/a.docx"), state))
        self.assertTrue(self.mod.is_archive(FakeFileInfo("/tmp/a.unknown", mime="application/zip"), state))

        # Malformed state never breaks Files.
        with tempfile.NamedTemporaryFile("w", suffix=".json", delete=False) as bad:
            bad.write("{not-json")
            bad_name = bad.name
        try:
            fallback = self.mod.load_state(bad_name)
            self.assertEqual(fallback["menuLevel"], 1)
            self.assertTrue(fallback["savePresets"])
        finally:
            os.unlink(bad_name)

    def test_gui_resolution_and_launch(self):
        with tempfile.TemporaryDirectory() as folder:
            gui = Path(folder) / "bitsquash-gui"
            gui.write_text("#!/bin/sh\n", encoding="utf-8")
            gui.chmod(0o755)
            state = self.state(gui=str(gui), menuLevel=1)
            self.assertEqual(self.mod.resolve_gui(state), str(gui))
            menu = self.mod.build_file_menu([FakeFileInfo("/tmp/a.zip")], state)
            action = next(item.action for item in menu if item.ident == "ExtractHere")
            self.assertEqual(action.action, "extract-here")
            with mock.patch.object(self.mod.subprocess, "Popen") as popen:
                self.assertTrue(self.mod.launch_action(action, state))
                argv = popen.call_args.args[0]
                self.assertEqual(argv, [str(gui), "--bitsquash-action", "extract-here",
                                        "--", "/tmp/a.zip"])
                self.assertTrue(popen.call_args.kwargs["start_new_session"])
            # Paths with spaces and Unicode stay single arguments.
            special = "/tmp/a file & café.zip"
            menu = self.mod.build_file_menu([FakeFileInfo(special)], state)
            argv = self.mod.action_argv(
                str(gui), next(item.action for item in menu if item.ident == "ExtractHere"))
            self.assertEqual(argv[-1], special)
            self.assertEqual(len(argv), 5)

    def test_missing_gui_returns_false(self):
        with tempfile.TemporaryDirectory() as folder:
            state = self.state(gui=os.path.join(folder, "missing"), menuLevel=1)
            with mock.patch.object(self.mod.shutil, "which", return_value=None), \
                 mock.patch.object(self.mod.os.path, "isfile", return_value=False):
                self.assertIsNone(self.mod.resolve_gui(state))
            with mock.patch.object(self.mod, "resolve_gui", return_value=None):
                menu = self.mod.build_file_menu([FakeFileInfo("/tmp/a.zip")], state)
                self.assertFalse(self.mod.launch_action(menu[0].action, state))

    def test_provider_builds_nautilus_menu_items(self):
        if getattr(self.mod, "Nautilus", None) is None:
            self.skipTest("Nautilus GI typelib not installed")
        # Constructing Nautilus menu items does not need a display.
        with tempfile.TemporaryDirectory() as folder:
            gui = Path(folder) / "bitsquash-gui"
            gui.write_text("#!/bin/sh\n", encoding="utf-8")
            gui.chmod(0o755)
            state = {
                "version": 1, "menuLevel": 2,
                "savePresets": [{"id": "builtin-0", "name": "Zip for anyone"}],
                "extractPresets": [{"id": "builtin-0", "name": "Unpack and tidy"}],
                "gui": str(gui), "archiveExtensions": ["zip"], "neverTreatAsArchives": [],
                "archiveMimeTypes": [],
            }
            provider = self.mod.BitsquashMenuProvider()
            with mock.patch.object(self.mod, "load_state", return_value=state):
                items = provider.get_file_items([FakeFileInfo("/tmp/a.zip")])
                background = provider.get_background_items(FakeFileInfo("/tmp/folder", is_dir=True))
            self.assertEqual(len(items), 1)
            self.assertEqual(items[0].props.label, "BitSquash")
            self.assertTrue(items[0].props.name.startswith("BitSquashNautilus::"))
            labels = [item.props.label for item in items[0].props.menu.get_items()]
            self.assertIn("Open in BitSquash", labels)
            self.assertIn("Extract Here", labels)
            self.assertEqual(len(background), 1)
            self.assertEqual(background[0].props.label, "BitSquash")
            background_labels = [item.props.label for item in background[0].props.menu.get_items()]
            self.assertEqual(background_labels, ["Compress this Folder with BitSquash…"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
