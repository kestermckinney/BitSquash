#!/usr/bin/env bash
# Add the BitSquash package repository and install BitSquash.
#
# One-line use:
#   curl -fsSL https://kestermckinney.github.io/BitSquash/install.sh | bash
#
# Options:
#   --yes, -y     Do not ask questions; use the detected desktop
#   --gnome       Install bitsquash-gnome
#   --kde         Install bitsquash-kde (when published)
#   --core-only   Install only bitsquash, without desktop integration
#   --all         Install every available bitsquash-<desktop> package
#   --help, -h    Show this help
#
# The repository and installer support Ubuntu 24.04 (noble) and its
# derivatives, Debian 13 (trixie), Fedora 44/45 (x86_64), and Arch Linux
# (x86_64). Future desktop integrations are found automatically as packages
# named bitsquash-<desktop>.
set -euo pipefail

REPO_URL="${BITSQUASH_REPOSITORY_URL:-https://kestermckinney.github.io/BitSquash}"
REPO_URL="${REPO_URL%/}"

ASSUME_YES=0
EXPLICIT=0
ALL_INTEGRATIONS=0
REQUESTED=()
FAMILY=""
SUITE=""
DETECTED=""

fail() {
    printf 'bitsquash installer: %s\n' "$*" >&2
    exit 1
}

usage() {
    cat <<'EOF'
Add the BitSquash package repository and install BitSquash.

One-line use:
  curl -fsSL https://kestermckinney.github.io/BitSquash/install.sh | bash

Options:
  --yes, -y     Do not ask questions; use the detected desktop
  --gnome       Install bitsquash-gnome
  --kde         Install bitsquash-kde (when published)
  --core-only   Install only bitsquash, without desktop integration
  --all         Install every available bitsquash-<desktop> package
  --help, -h    Show this help
EOF
}

while [ "$#" -gt 0 ]; do
    case "$1" in
        -y|--yes) ASSUME_YES=1 ;;
        --gnome) EXPLICIT=1; REQUESTED+=("gnome") ;;
        --kde) EXPLICIT=1; REQUESTED+=("kde") ;;
        --core-only) EXPLICIT=1; REQUESTED=() ;;
        --all) EXPLICIT=1; ALL_INTEGRATIONS=1 ;;
        -h|--help) usage; exit 0 ;;
        *) fail "unknown option '$1' (use --help)" ;;
    esac
    shift
done

as_root() {
    if [ "$(id -u)" -eq 0 ]; then
        "$@"
    elif command -v sudo >/dev/null 2>&1; then
        sudo "$@"
    else
        fail "root privileges are required; install sudo or run this as root"
    fi
}

if ! command -v curl >/dev/null 2>&1; then
    fail "curl is required"
fi

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

download() {
    curl -fsSL "$1" -o "$2" || fail "could not download $1"
}

# Read the distribution information without letting it overwrite our variables.
OS_ID=""
OS_LIKE=""
UBUNTU_CODENAME=""
VERSION_CODENAME=""
VERSION_ID=""
if [ -r /etc/os-release ]; then
    while IFS='=' read -r key value; do
        value="${value%\"}"
        value="${value#\"}"
        case "$key" in
            ID) OS_ID="$value" ;;
            ID_LIKE) OS_LIKE="$value" ;;
            UBUNTU_CODENAME) UBUNTU_CODENAME="$value" ;;
            VERSION_CODENAME) VERSION_CODENAME="$value" ;;
            VERSION_ID) VERSION_ID="$value" ;;
        esac
    done < /etc/os-release
fi
lower_id="$(printf '%s' "$OS_ID" | tr '[:upper:]' '[:lower:]')"
lower_like="$(printf '%s' "$OS_LIKE" | tr '[:upper:]' '[:lower:]')"

if command -v apt-get >/dev/null 2>&1 &&
   { [ "$lower_id" = "ubuntu" ] || [ "$lower_id" = "debian" ] || [ "$lower_id" = "linuxmint" ] ||
     [ "$lower_id" = "pop" ] || [ "$lower_id" = "elementary" ] || [ "$lower_id" = "zorin" ] ||
     [[ " $lower_like " == *" ubuntu "* ]] || [[ " $lower_like " == *" debian "* ]]; }; then
    FAMILY="apt"
    SUITE="${UBUNTU_CODENAME:-$VERSION_CODENAME}"
    [ -n "$SUITE" ] || fail "could not determine the distribution codename"
    [ "$(dpkg --print-architecture)" = "amd64" ] ||
        fail "this APT repository currently contains amd64 packages only"
    if ! curl -fsSL "$REPO_URL/apt/$SUITE/dists/$SUITE/InRelease" -o /dev/null 2>/dev/null; then
        fail "no APT repository is published for suite '$SUITE' (Ubuntu 24.04 and Debian 13 are supported)"
    fi
elif command -v pacman >/dev/null 2>&1 &&
     { [ "$lower_id" = "arch" ] || [[ " $lower_like " == *" arch "* ]]; }; then
    FAMILY="pacman"
    [ "$(uname -m)" = "x86_64" ] ||
        fail "this Pacman repository currently contains x86_64 packages only"
elif command -v dnf >/dev/null 2>&1 &&
     { [ "$lower_id" = "fedora" ] || [[ " $lower_like " == *" fedora "* ]]; }; then
    FAMILY="dnf"
    [ "$(uname -m)" = "x86_64" ] ||
        fail "this DNF repository currently contains x86_64 packages only"
    FEDORA_RELEASE="$(rpm -E %fedora 2>/dev/null | tr -d '[:space:]')"
    if ! [[ "$FEDORA_RELEASE" =~ ^[0-9]+$ ]]; then
        FEDORA_RELEASE="$VERSION_ID"
    fi
    if ! [[ "$FEDORA_RELEASE" =~ ^[0-9]+$ ]]; then
        fail "could not determine the Fedora release"
    fi
    if ! curl -fsSL "$REPO_URL/rpm/$FEDORA_RELEASE/x86_64/repodata/repomd.xml" -o /dev/null 2>/dev/null; then
        fail "no RPM repository is published for Fedora $FEDORA_RELEASE (Fedora 44 and 45 are supported)"
    fi
else
    fail "unsupported distribution; packages are available for Ubuntu 24.04 derivatives, Debian 13, Fedora 44/45 and Arch Linux"
fi

install_apt_repository() {
    download "$REPO_URL/key.gpg" "$tmp/key.gpg"
    as_root install -d -m 0755 /etc/apt/keyrings
    as_root install -m 0644 "$tmp/key.gpg" /etc/apt/keyrings/bitsquash.gpg
    printf 'deb [signed-by=/etc/apt/keyrings/bitsquash.gpg] %s/apt/%s %s main\n' "$REPO_URL" "$SUITE" "$SUITE" |
        as_root tee /etc/apt/sources.list.d/bitsquash.list >/dev/null
    as_root apt-get update
}

install_dnf_repository() {
    download "$REPO_URL/key.asc" "$tmp/key.asc"
    as_root rpm --import "$tmp/key.asc"
    cat <<EOF | as_root tee /etc/yum.repos.d/bitsquash.repo >/dev/null
[bitsquash]
name=BitSquash
baseurl=$REPO_URL/rpm/\$releasever/\$basearch/
enabled=1
gpgcheck=1
repo_gpgcheck=1
gpgkey=$REPO_URL/key.asc
EOF
    as_root dnf --disablerepo='*' --enablerepo=bitsquash makecache --refresh
}

install_pacman_repository() {
    if ! command -v gpg >/dev/null 2>&1; then
        as_root pacman -S --needed --noconfirm gnupg
    fi
    if [ ! -d /etc/pacman.d/gnupg ] ||
       ! as_root gpg --homedir /etc/pacman.d/gnupg --batch --with-colons --list-secret-keys 2>/dev/null | grep -q '^sec:'; then
        as_root pacman-key --init
    fi
    download "$REPO_URL/key.asc" "$tmp/key.asc"
    as_root pacman-key --add "$tmp/key.asc"
    local fingerprint
    fingerprint="$(gpg --show-keys --with-colons "$tmp/key.asc" | awk -F: '/^fpr/{print $10; exit}')"
    [ -n "$fingerprint" ] || fail "could not read the repository signing key"
    as_root pacman-key --lsign-key "$fingerprint"
    if ! grep -q '^\[bitsquash\]' /etc/pacman.conf 2>/dev/null; then
        printf '\n[bitsquash]\nSigLevel = Required DatabaseOptional\nServer = %s/arch/$arch\n' "$REPO_URL" |
            as_root tee -a /etc/pacman.conf >/dev/null
    fi
    as_root pacman -Sy --noconfirm
}

package_available() {
    case "$FAMILY" in
        apt) apt-cache show "$1" >/dev/null 2>&1 ;;
        pacman) pacman -Si "$1" >/dev/null 2>&1 ;;
        dnf)
            [ -n "$(as_root dnf --disablerepo='*' --enablerepo=bitsquash repoquery --available \
                --queryformat '%{name}' "$1" 2>/dev/null)" ]
            ;;
    esac
}

available_integrations() {
    local names=()
    local name
    case "$FAMILY" in
        apt)
            mapfile -t names < <(apt-cache pkgnames bitsquash- 2>/dev/null | sed -n 's/^bitsquash-//p' | sort -u)
            ;;
        pacman)
            mapfile -t names < <(pacman -Slq bitsquash 2>/dev/null | sed -n 's/^bitsquash-//p' | sort -u)
            ;;
        dnf)
            mapfile -t names < <(as_root dnf --disablerepo='*' --enablerepo=bitsquash repoquery --available \
                --queryformat '%{name}\n' 'bitsquash-*' 2>/dev/null | sed -n 's/^bitsquash-//p' | sort -u)
            ;;
    esac
    for name in "${names[@]}"; do
        [ -n "$name" ] || continue
        case "$name" in
            debug*|dbgsym) continue ;;
        esac
        if package_available "bitsquash-$name"; then
            printf '%s\n' "$name"
        fi
    done
}

integration_label() {
    case "$1" in
        gnome) printf 'GNOME Files menu and Sushi preview' ;;
        kde) printf 'Dolphin context menu and presets' ;;
        *) printf '%s integration' "$1" ;;
    esac
}

desktop="$(printf '%s %s %s' "${XDG_CURRENT_DESKTOP:-}" "${XDG_SESSION_DESKTOP:-}" "${DESKTOP_SESSION:-}" |
    tr '[:upper:]' '[:lower:]')"
if [[ "$desktop" == *kde* || "$desktop" == *plasma* ]]; then
    DETECTED="kde"
elif [[ "$desktop" == *gnome* || "$desktop" == *ubuntu* ]]; then
    DETECTED="gnome"
fi

case "$FAMILY" in
    apt) install_apt_repository ;;
    pacman) install_pacman_repository ;;
    dnf) install_dnf_repository ;;
esac

AVAILABLE=()
while IFS= read -r integration; do
    [ -n "$integration" ] && AVAILABLE+=("$integration")
done < <(available_integrations)

SELECTED=()
if [ "$EXPLICIT" -eq 1 ]; then
    if [ "$ALL_INTEGRATIONS" -eq 1 ]; then
        SELECTED=("${AVAILABLE[@]}")
    else
        for want in "${REQUESTED[@]}"; do
            if [[ " ${AVAILABLE[*]-} " == *" $want "* ]]; then
                SELECTED+=("$want")
            else
                fail "bitsquash-$want is not published in the repository yet"
            fi
        done
    fi
else
    interactive=0
    if [ "$ASSUME_YES" -eq 0 ] && exec 3<>/dev/tty 2>/dev/null; then
        interactive=1
    fi
    if [ "$interactive" -eq 1 ]; then
        printf 'BitSquash packages available in the repository:\n' >&3
        for integration in "${AVAILABLE[@]}"; do
            printf '  bitsquash-%s — %s\n' "$integration" "$(integration_label "$integration")" >&3
        done
        for integration in "${AVAILABLE[@]}"; do
            default="no"
            [ "$integration" = "$DETECTED" ] && default="yes"
            suffix="[y/N]"
            [ "$default" = "yes" ] && suffix="[Y/n]"
            while true; do
                printf 'Install bitsquash-%s (%s)? %s ' "$integration" "$(integration_label "$integration")" "$suffix" >&3
                if ! read -r answer <&3; then answer="$default"; fi
                answer="$(printf '%s' "$answer" | tr '[:upper:]' '[:lower:]')"
                [ -n "$answer" ] || answer="$default"
                case "$answer" in
                    y|yes) SELECTED+=("$integration"); break ;;
                    n|no) break ;;
                    *) printf 'Please answer y or n.\n' >&3 ;;
                esac
            done
        done
        exec 3>&-
    elif [ -n "$DETECTED" ] && [[ " ${AVAILABLE[*]-} " == *" $DETECTED "* ]]; then
        SELECTED+=("$DETECTED")
    fi
fi

PACKAGES=("bitsquash")
for integration in "${SELECTED[@]}"; do
    PACKAGES+=("bitsquash-$integration")
done

printf 'Installing: %s\n' "${PACKAGES[*]}"
case "$FAMILY" in
    apt)
        as_root env DEBIAN_FRONTEND=noninteractive apt-get install -y "${PACKAGES[@]}"
        ;;
    pacman)
        # A full sync avoids a partial upgrade after adding the new repository.
        as_root pacman -Syu --needed --noconfirm "${PACKAGES[@]}"
        ;;
    dnf)
        as_root dnf install -y "${PACKAGES[@]}"
        ;;
esac

printf 'BitSquash is installed. Run "bitsquash help" or open BitSquash from your applications menu.\n'
