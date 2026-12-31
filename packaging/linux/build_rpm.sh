#!/usr/bin/env bash
# Build Fedora/RHEL RPMs without touching the user's rpmbuild directory.
#
# Usage:
#   packaging/linux/build_rpm.sh [--nodeps]
#
# Set BITSQUASH_QT_ROOT to a Qt 6 installation (or let CMake find the distro
# Qt 6 packages). The Fedora spec lists the normal BuildRequires.
set -euo pipefail

repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
version="$(sed -n 's/^project(BitSquash VERSION \([0-9.]*\).*/\1/p' "$repo/CMakeLists.txt")"
[ -n "$version" ] || { echo "Cannot read version from CMakeLists.txt" >&2; exit 1; }

topdir="${BITSQUASH_RPM_TOPDIR:-$repo/build/rpm}"
outdir="${BITSQUASH_PACKAGE_DIR:-$repo/build/packages}"
mkdir -p "$topdir"/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS} "$outdir"

tarball="$topdir/SOURCES/bitsquash-$version.tar.gz"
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
    --exclude='*.tar.gz' \
    --transform "s,^\./,bitsquash-$version/," \
    -czf "$tarball" .

cp "$repo/packaging/linux/fedora/bitsquash.spec" "$topdir/SPECS/bitsquash.spec"
sed -i "s/^Version:.*/Version:        $version/" "$topdir/SPECS/bitsquash.spec"

flags=()
if [ "${1:-}" = "--nodeps" ] || [ "${BITSQUASH_RPM_NODEPS:-0}" = "1" ]; then
    flags+=(--nodeps)
fi

rpmbuild -bb --define "_topdir $topdir" "${flags[@]}" "$topdir/SPECS/bitsquash.spec"
find "$topdir/RPMS" -type f -name '*.rpm' -exec cp -f {} "$outdir/" \;
echo "RPMs written to $outdir"
