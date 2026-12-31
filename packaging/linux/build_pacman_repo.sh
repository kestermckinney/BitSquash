#!/usr/bin/env bash
# Build a Pacman repository under <site>/arch/<arch> from built packages.
#
# Usage:
#   packaging/linux/build_pacman_repo.sh <site-dir> <arch> <package-dir>
#
# If GPG_KEY_ID is set, package signatures and the database signature are
# written with that key (already imported into GNUPGHOME). If the key has a
# passphrase, set GPG_PASSPHRASE (or GPG_PASSPHRASE_FILE).
set -euo pipefail

site="${1:?site directory required}"
arch="${2:?architecture required (for example x86_64)}"
package_dir="${3:?directory containing .pkg.tar.zst files required}"

command -v repo-add >/dev/null || { echo "repo-add is required (install pacman)" >&2; exit 1; }

packages=("$package_dir"/*.pkg.tar.zst)
[ -e "${packages[0]}" ] || { echo "No .pkg.tar.zst files found in $package_dir" >&2; exit 1; }

root="$site/arch/$arch"
rm -rf "$root"
mkdir -p "$root"
cp "${packages[@]}" "$root/"

(
    cd "$root"
    repo-add --include-sigs bitsquash.db.tar.gz *.pkg.tar.zst
)

if [[ -n "${GPG_KEY_ID:-}" ]]; then
    gpg_args=(--batch --yes --pinentry-mode loopback --local-user "$GPG_KEY_ID")
    if [ -n "${GPG_PASSPHRASE_FILE:-}" ]; then
        gpg_args+=(--passphrase-file "$GPG_PASSPHRASE_FILE")
    elif [ -n "${GPG_PASSPHRASE:-}" ]; then
        gpg_args+=(--passphrase "$GPG_PASSPHRASE")
    fi
    for package in "$root"/*.pkg.tar.zst; do
        gpg "${gpg_args[@]}" --detach-sign --no-armor "$package"
    done
    gpg "${gpg_args[@]}" --detach-sign --no-armor -o "$root/bitsquash.db.tar.gz.sig" "$root/bitsquash.db.tar.gz"
    gpg "${gpg_args[@]}" --detach-sign --no-armor -o "$root/bitsquash.files.tar.gz.sig" "$root/bitsquash.files.tar.gz"
fi

# Pacman requests the extensionless names; copy instead of leaving symlinks so
# the tree can be carried through GitHub Actions artifacts.
for pair in "bitsquash.db.tar.gz:bitsquash.db" "bitsquash.files.tar.gz:bitsquash.files" \
            "bitsquash.db.tar.gz.sig:bitsquash.db.sig" "bitsquash.files.tar.gz.sig:bitsquash.files.sig"; do
    source="${pair%%:*}"
    target="${pair##*:}"
    if [ -f "$root/$source" ]; then
        rm -f "$root/$target"
        cp -f "$root/$source" "$root/$target"
    fi
done

echo "Pacman repository written to $root"
