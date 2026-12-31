#!/usr/bin/env bash
# Build a DNF repository under <site>/rpm/<releasever>/<basearch> from RPMs.
#
# Usage:
#   packaging/linux/build_dnf_repo.sh <site-dir> <releasever> <basearch> <rpm-dir>
#
# If GPG_KEY_ID is set, packages and repodata are signed with that key (already
# imported into GNUPGHOME). If the key has a passphrase, set GPG_PASSPHRASE or
# GPG_PASSPHRASE_FILE.
set -euo pipefail

site="${1:?site directory required}"
releasever="${2:?Fedora release required (for example 45)}"
basearch="${3:?basearch required (for example x86_64)}"
rpm_dir="${4:?directory containing .rpm files required}"

command -v createrepo_c >/dev/null || { echo "createrepo_c is required" >&2; exit 1; }
command -v rpm >/dev/null || { echo "rpm is required" >&2; exit 1; }

rpms=()
for rpm in "$rpm_dir"/*.rpm; do
    [ -e "$rpm" ] || continue
    case "$(basename "$rpm")" in
        *-debuginfo-*|*-debugsource-*|*-debug-*) continue ;;
    esac
    rpms+=("$rpm")
done
[ "${#rpms[@]}" -gt 0 ] || { echo "No release .rpm files found in $rpm_dir" >&2; exit 1; }

root="$site/rpm/$releasever/$basearch"
rm -rf "$root"
mkdir -p "$root"
cp "${rpms[@]}" "$root/"

if [[ -n "${GPG_KEY_ID:-}" ]]; then
    gpg_args=(--batch --yes --pinentry-mode loopback --local-user "$GPG_KEY_ID")
    if [ -n "${GPG_PASSPHRASE_FILE:-}" ]; then
        gpg_args+=(--passphrase-file "$GPG_PASSPHRASE_FILE")
    elif [ -n "${GPG_PASSPHRASE:-}" ]; then
        gpg_args+=(--passphrase "$GPG_PASSPHRASE")
    fi

    # rpm invokes gpg directly; wrap it so a passphrase can be supplied too.
    wrapper="$(mktemp)"
    trap 'rm -f "$wrapper"' EXIT
    cat > "$wrapper" <<'WRAPPER'
#!/bin/sh
if [ -n "${GPG_PASSPHRASE_FILE:-}" ]; then
    exec gpg --batch --pinentry-mode loopback --passphrase-file "$GPG_PASSPHRASE_FILE" "$@"
elif [ -n "${GPG_PASSPHRASE:-}" ]; then
    exec gpg --batch --pinentry-mode loopback --passphrase "$GPG_PASSPHRASE" "$@"
else
    exec gpg --batch --pinentry-mode loopback "$@"
fi
WRAPPER
    chmod 0700 "$wrapper"
    if [ -n "${GPG_PASSPHRASE:-}" ]; then export GPG_PASSPHRASE; fi
    if [ -n "${GPG_PASSPHRASE_FILE:-}" ]; then export GPG_PASSPHRASE_FILE; fi
    rpm --define "__gpg $wrapper" --define "_gpg_name $GPG_KEY_ID" --addsign "$root"/*.rpm
fi

createrepo_c "$root"

if [[ -n "${GPG_KEY_ID:-}" ]]; then
    gpg "${gpg_args[@]}" --armor --detach-sign -o "$root/repodata/repomd.xml.asc" "$root/repodata/repomd.xml"
fi

echo "DNF repository written to $root"
