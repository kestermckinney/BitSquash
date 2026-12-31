#!/usr/bin/env bash
# Build Arch Linux packages without touching the user's PKGBUILD checkout.
#
# Usage:
#   packaging/linux/build_arch.sh [--nodeps]
#
# Set BITSQUASH_QT_ROOT to a Qt 6 installation (or let CMake find the distro
# Qt 6 packages). The PKGBUILD lists the normal Arch dependencies.
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
version="$(sed -n 's/^project(BitSquash VERSION \([0-9.]*\).*/\1/p' "$repo/CMakeLists.txt")"
[ -n "$version" ] || { echo "Cannot read version from CMakeLists.txt" >&2; exit 1; }

command -v makepkg >/dev/null || { echo "makepkg is required (install pacman/base-devel)" >&2; exit 1; }

topdir="${BITSQUASH_ARCH_BUILDDIR:-$repo/build/arch}"
outdir="${BITSQUASH_PACKAGE_DIR:-$repo/build/packages}"
mkdir -p "$topdir" "$outdir"
rm -f "$topdir"/*.pkg.tar.*

tarball="$topdir/bitsquash-$version.tar.gz"
echo "Creating source archive: $tarball"
tar -C "$repo" \
    --exclude=./build \
    --exclude=./.git \
    --exclude=./.codegraph \
    --exclude=./.flatpak-builder \
    --exclude=./target \
    --exclude=./.venv \
    --exclude=./.release-secrets \
    --exclude='./*.sublime-workspace' \
    --exclude='*/__pycache__' \
    --exclude='*.pyc' \
    --exclude='*.rpm' \
    --exclude='*.deb' \
    --exclude='*.pkg.tar.*' \
    --exclude='*.tar.gz' \
    --transform "s,^\./,bitsquash-$version/," \
    -czf "$tarball" .

cp "$repo/packaging/linux/arch/PKGBUILD" "$topdir/PKGBUILD"
sed -i "s/^pkgver=.*/pkgver=$version/" "$topdir/PKGBUILD"

flags=(-f -C --noconfirm)
if [ "${1:-}" = "--nodeps" ] || [ "${BITSQUASH_ARCH_NODEPS:-0}" = "1" ]; then
    flags+=(--nodeps)
fi

(cd "$topdir" && makepkg "${flags[@]}")
find "$outdir" -maxdepth 1 -type f -name '*.pkg.tar.*' -delete
find "$topdir" -maxdepth 1 -type f -name '*.pkg.tar.*' -exec cp -f {} "$outdir/" \;
echo "Arch packages written to $outdir"
