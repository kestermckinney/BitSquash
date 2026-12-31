#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Build Debian/Ubuntu .deb files for BitSquash.

This helper is useful on a machine (such as a Fedora CI runner) that can
compile BitSquash but does not have dpkg-deb. On Debian and Ubuntu the
authoritative package build is:

    dpkg-buildpackage -us -uc -b

which uses debian/control, debian/rules and dh_shlibdeps. This script uses
the same compiled staging tree and package split, and writes standard ar
archives with control.tar.gz and data.tar.gz members.

Usage:
    python3 packaging/linux/build_deb.py [--build-dir DIR] [--output DIR]
                                         [--version VERSION] [--qt-root DIR]
"""

from __future__ import annotations

import argparse
import gzip
import io
import os
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
ARCH_FOR_MACHINE = {
    "x86_64": "amd64",
    "amd64": "amd64",
    "aarch64": "arm64",
    "arm64": "arm64",
    "ppc64le": "ppc64el",
    "s390x": "s390x",
}


def project_version() -> str:
    for line in (REPO / "CMakeLists.txt").read_text(encoding="utf-8").splitlines():
        if line.startswith("project(BitSquash VERSION "):
            return line.split("VERSION", 1)[1].split()[0]
    raise RuntimeError("Cannot read version from CMakeLists.txt")


def run(command: list[str], *, env: dict[str, str] | None = None) -> None:
    print("+", " ".join(command), flush=True)
    subprocess.run(command, check=True, cwd=REPO, env=env)


def build_and_stage(args: argparse.Namespace) -> Path:
    build_dir = Path(args.build_dir).resolve()
    stage = build_dir / "deb-stage"
    env = os.environ.copy()
    if args.qt_root:
        env["CMAKE_PREFIX_PATH"] = args.qt_root
    if not (build_dir / "CMakeCache.txt").exists():
        configure = [
            "cmake", "-S", str(REPO), "-B", str(build_dir), "-G", "Ninja",
            "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_INSTALL_PREFIX=/usr",
            "-DBITSQUASH_FETCH_7ZIP=OFF",
        ]
        if args.qt_root:
            configure.append(f"-DCMAKE_PREFIX_PATH={args.qt_root}")
        run(configure, env=env)
    run(["cmake", "--build", str(build_dir), "--parallel"], env=env)
    if stage.exists():
        shutil.rmtree(stage)
    env["DESTDIR"] = str(stage)
    run(["cmake", "--install", str(build_dir)], env=env)
    return stage


def copy_into(stage: Path, root: Path, entries: list[str]) -> None:
    for entry in entries:
        source = stage / entry
        if not source.exists():
            raise RuntimeError(f"Missing installed file or directory: {source}")
        target = root / entry
        target.parent.mkdir(parents=True, exist_ok=True)
        if source.is_dir():
            shutil.copytree(source, target, symlinks=True)
        else:
            shutil.copy2(source, target)


def shlib_depends(binaries: list[Path]) -> str | None:
    """Use the native Debian shlibs database when dpkg-shlibdeps is available."""
    if not (shutil.which("dpkg-shlibdeps") and shutil.which("dpkg")):
        return None
    with tempfile.TemporaryDirectory() as temp:
        temp_dir = Path(temp)
        debian = temp_dir / "debian"
        debian.mkdir()
        (debian / "control").write_text(
            "Source: bitsquash\n\nPackage: bitsquash\nArchitecture: any\n",
            encoding="utf-8",
        )
        (debian / "changelog").write_text(
            (REPO / "debian/changelog").read_text(encoding="utf-8"),
            encoding="utf-8",
        )
        try:
            result = subprocess.run(
                ["dpkg-shlibdeps", "-O", *[str(path) for path in binaries]],
                cwd=temp_dir, capture_output=True, text=True, check=True,
            )
        except subprocess.CalledProcessError:
            # A Qt kit installed outside dpkg (for example by install-qt-action) has
            # no package metadata; fall back to the base dependency list.
            return None
    for line in result.stdout.splitlines():
        if line.startswith("shlibs:Depends="):
            value = line.split("=", 1)[1].strip()
            return value or None
    return None


def add_metadata(root: Path, package: str, version: str, arch: str, description: str,
                 depends: str, recommends: str | None, section: str = "utils") -> None:
    control = {
        "Package": package,
        "Version": f"{version}-1",
        "Architecture": arch,
        "Maintainer": "Paul McKinney <paul.mckinney@me.com>",
        "Installed-Size": str(sum(
            path.stat().st_size for path in root.rglob("*") if path.is_file() and not path.is_symlink()
        ) // 1024 or 1),
        "Depends": depends,
        "Section": section,
        "Priority": "optional",
        "Homepage": "https://kestermckinney.github.io/projects/bitsquash.html",
        "Description": description,
    }
    if recommends:
        control["Recommends"] = recommends
    doc_name = package
    doc = root / "usr/share/doc" / doc_name
    doc.mkdir(parents=True, exist_ok=True)
    shutil.copy2(REPO / "debian/copyright", doc / "copyright")
    shutil.copy2(REPO / "README.md", doc / "README.md")
    with gzip.open(doc / "changelog.Debian.gz", "wt", encoding="utf-8") as changelog:
        changelog.write((REPO / "debian/changelog").read_text(encoding="utf-8"))
    text = "\n".join(f"{key}: {value}" for key, value in control.items()) + "\n"
    debian_dir = root / "DEBIAN"
    debian_dir.mkdir(exist_ok=True)
    (debian_dir / "control").write_text(text, encoding="utf-8")
    (debian_dir / "md5sums").write_text("", encoding="utf-8")


def tar_gz_bytes(root: Path, prefix: str = "./") -> bytes:
    buffer = io.BytesIO()
    with gzip.GzipFile(fileobj=buffer, mode="wb", mtime=0) as gz:
        with tarfile.open(fileobj=gz, mode="w", format=tarfile.GNU_FORMAT) as archive:
            for path in sorted(root.rglob("*")):
                arcname = prefix + str(path.relative_to(root))
                if path.is_dir():
                    info = archive.gettarinfo(str(path), arcname=arcname)
                    info.uid = info.gid = 0
                    info.uname = info.gname = "root"
                    info.mode = 0o755
                    archive.addfile(info)
                elif path.is_file():
                    info = archive.gettarinfo(str(path), arcname=arcname)
                    info.uid = info.gid = 0
                    info.uname = info.gname = "root"
                    info.mode = 0o755 if os.access(path, os.X_OK) else 0o644
                    with path.open("rb") as handle:
                        archive.addfile(info, handle)
    return buffer.getvalue()


def make_deb(output: Path, root: Path) -> None:
    control_bytes = tar_gz_bytes(root / "DEBIAN")
    with tempfile.TemporaryDirectory() as temp:
        temp_dir = Path(temp)
        data_root = temp_dir / "data"
        data_root.mkdir()
        for child in root.iterdir():
            if child.name == "DEBIAN":
                continue
            target = data_root / child.name
            if child.is_dir():
                shutil.copytree(child, target, symlinks=True)
            else:
                shutil.copy2(child, target)
        data_bytes = tar_gz_bytes(data_root)
        (temp_dir / "debian-binary").write_bytes(b"2.0\n")
        (temp_dir / "control.tar.gz").write_bytes(control_bytes)
        (temp_dir / "data.tar.gz").write_bytes(data_bytes)
        output.parent.mkdir(parents=True, exist_ok=True)
        if output.exists():
            output.unlink()
        print("+ ar rc", output, "debian-binary control.tar.gz data.tar.gz", flush=True)
        subprocess.run(
            ["ar", "rc", str(output), "debian-binary", "control.tar.gz", "data.tar.gz"],
            check=True, cwd=temp_dir,
        )


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", default=str(REPO / "build" / "linux-deb"))
    parser.add_argument("--output", default=str(REPO / "build" / "packages"))
    parser.add_argument("--version", default=None)
    parser.add_argument("--qt-root", default=os.environ.get("BITSQUASH_QT_ROOT", ""))
    args = parser.parse_args()
    version = args.version or project_version()
    arch = ARCH_FOR_MACHINE.get(os.uname().machine, os.uname().machine)
    output = Path(args.output).resolve()
    stage = build_and_stage(args)

    with tempfile.TemporaryDirectory() as temp:
        temp_path = Path(temp)
        main_root = temp_path / "main"
        gnome_root = temp_path / "gnome"
        copy_into(stage, main_root, [
            "usr/bin/bitsquash",
            "usr/bin/bitsquash-gui",
            "usr/share/applications/org.bitsquash.BitSquash.desktop",
            "usr/share/dbus-1/services/org.bitsquash.BitSquash.service",
            "usr/share/metainfo/org.bitsquash.BitSquash.metainfo.xml",
            "usr/share/icons/hicolor/scalable/apps/org.bitsquash.BitSquash.svg",
            "usr/share/icons/hicolor/256x256/apps/org.bitsquash.BitSquash.png",
            "usr/share/doc/bitsquash",
            "usr/lib/sushi/plugins-1/bitsquash-sushi.js",
        ])
        # 7zip is a runtime dependency; on Debian/Ubuntu the native shlibs helper
        # adds the exact Qt and system library packages when it is available.
        libraries = shlib_depends([
            stage / "usr/bin/bitsquash",
            stage / "usr/bin/bitsquash-gui",
        ])
        base_depends = "7zip | p7zip-full, hicolor-icon-theme"
        depends = f"{base_depends}, {libraries}" if libraries else \
            f"{base_depends}, libc6, libstdc++6, libgcc-s1"
        add_metadata(
            main_root, "bitsquash", version, arch,
            "Free archive manager for ZIP and 7-Zip archives\n"
            " BitSquash creates, opens and edits ZIP and 7-Zip archives, and opens or\n"
            " creates TAR, XAR and ISO archives. It works from its own window, from\n"
            " GNOME Files and from the command line.",
            depends, "bitsquash-gnome",
        )
        main_deb = output / f"bitsquash_{version}-1_{arch}.deb"
        make_deb(main_deb, main_root)

        copy_into(stage, gnome_root, [
            "usr/share/nautilus-python/extensions/bitsquash-nautilus.py",
        ])
        add_metadata(
            gnome_root, "bitsquash-gnome", version, "all",
            "GNOME Files integration for BitSquash\n"
            " Adds BitSquash actions to the GNOME Files (Nautilus) context menu.",
            f"bitsquash (= {version}-1), nautilus, python3-nautilus",
            "gnome-sushi", section="gnome",
        )
        gnome_deb = output / f"bitsquash-gnome_{version}-1_all.deb"
        make_deb(gnome_deb, gnome_root)

        kde_root = temp_path / "kde"
        copy_into(stage, kde_root, [
            "usr/share/bitsquash/kde-integration",
        ])
        add_metadata(
            kde_root, "bitsquash-kde", version, "all",
            "Dolphin integration for BitSquash\n"
            " Adds BitSquash actions and presets to the Dolphin context menu.",
            f"bitsquash (= {version}-1), dolphin",
            None, section="kde",
        )
        kde_deb = output / f"bitsquash-kde_{version}-1_all.deb"
        make_deb(kde_deb, kde_root)

    print(f"Built {main_deb}")
    print(f"Built {gnome_deb}")
    print(f"Built {kde_deb}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
