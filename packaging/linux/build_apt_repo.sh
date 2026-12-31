#!/usr/bin/env bash
# Build a signed APT repository under <site>/apt/<suite> from built .deb files.
#
# Usage:
#   packaging/linux/build_apt_repo.sh <site-dir> <suite> <arch> <deb-dir>
#
# The signing key must already be imported into the active GNUPGHOME.
# Set GPG_KEY_ID to the secret key fingerprint or ID. If the key has a
# passphrase, set GPG_PASSPHRASE (or GPG_PASSPHRASE_FILE); an unencrypted key
# needs neither.
set -euo pipefail

site="${1:?site directory required}"
suite="${2:?suite required (for example noble)}"
arch="${3:?architecture required (for example amd64)}"
deb_dir="${4:?directory containing .deb files required}"

: "${GPG_KEY_ID:?set GPG_KEY_ID to the imported signing key}"

command -v apt-ftparchive >/dev/null || { echo "apt-ftparchive is required (install apt-utils)" >&2; exit 1; }
command -v gpg >/dev/null || { echo "gpg is required" >&2; exit 1; }

debs=("$deb_dir"/*.deb)
[ -e "${debs[0]}" ] || { echo "No .deb files found in $deb_dir" >&2; exit 1; }

root="$site/apt/$suite"
pool="$root/pool/main/b/bitsquash"
dist="$root/dists/$suite"
rm -rf "$root"
mkdir -p "$pool" "$dist/main/binary-$arch"
cp "${debs[@]}" "$pool/"

(
    cd "$root"
    apt-ftparchive packages pool > "$dist/main/binary-$arch/Packages"
)
gzip -9 -n -c "$dist/main/binary-$arch/Packages" > "$dist/main/binary-$arch/Packages.gz"

(
    cd "$dist"
    apt-ftparchive \
        -o APT::FTPArchive::Release::Origin=BitSquash \
        -o APT::FTPArchive::Release::Label=BitSquash \
        -o APT::FTPArchive::Release::Suite="$suite" \
        -o APT::FTPArchive::Release::Codename="$suite" \
        -o APT::FTPArchive::Release::Architectures="$arch" \
        -o APT::FTPArchive::Release::Components=main \
        -o "APT::FTPArchive::Release::Description=BitSquash packages for $suite" \
        release .
) > "$root/dists/Release.tmp"
mv "$root/dists/Release.tmp" "$dist/Release"

gpg_args=(--batch --yes --pinentry-mode loopback --local-user "$GPG_KEY_ID" --digest-algo SHA256)
if [ -n "${GPG_PASSPHRASE_FILE:-}" ]; then
    gpg_args+=(--passphrase-file "$GPG_PASSPHRASE_FILE")
elif [ -n "${GPG_PASSPHRASE:-}" ]; then
    gpg_args+=(--passphrase "$GPG_PASSPHRASE")
fi
gpg "${gpg_args[@]}" --clearsign -o "$dist/InRelease" "$dist/Release"
gpg "${gpg_args[@]}" --armor --detach-sign -o "$dist/Release.gpg" "$dist/Release"

echo "APT repository written to $root"
