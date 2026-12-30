#!/usr/bin/env bash
# Copyright (C) 2026 Paul McKinney
# SPDX-License-Identifier: GPL-3.0-or-later
#
# build_installer.sh
#
# Builds the direct download of BitSquash: a signed, notarized installer package
# inside a disk image. BitSquash is not offered in the Mac App Store.
#
# The app is a universal (Apple silicon and Intel) Release build that runs on
# macOS 13 or later. The script refuses an app with a binary that would not
# load on such a Mac.
#
# Usage:
#   ./build_installer.sh [options]
#
# Options:
#   --sign        Sign with the Developer ID certificates
#   --notarize    Send the package and the disk image to Apple (implies --sign)
#   --dmg         Wrap the package in a disk image
#   --all         Same as --sign --notarize --dmg
#   --skip-build  Package the app that is already in BITSQUASH_BUILD_DIR
#
# Environment:
#   QT_MACOS            Qt macOS kit with Qt WebEngine and Qt PDF
#                       (default ~/Qt/6.11.1/macos)
#   BITSQUASH_BUILD_DIR CMake build directory (default build/installer/app)
#   SIGN_IDENTITY       Developer ID Application certificate
#   INSTALLER_IDENTITY  Developer ID Installer certificate
#   NOTARIZE_KEYCHAIN_PROFILE
#                       Credentials stored with: xcrun notarytool store-credentials
#   NOTARY_API_KEY_PATH App Store Connect API key (.p8). When set, it is used
#                       with NOTARY_API_KEY_ID and NOTARY_API_ISSUER instead of
#                       the keychain profile. The release workflow does this.
#
# The results are in build/installer/output.

set -euo pipefail

# Keep in step with the os-version in distribution.xml.
MIN_MACOS="13.0"
ARCHS=(arm64 x86_64)
BUNDLE_ID="org.bitsquash.BitSquash"

TEAM_ID="${TEAM_ID:-2PY624KHXH}"
SIGN_IDENTITY="${SIGN_IDENTITY:-Developer ID Application: Paul McKinney (${TEAM_ID})}"
INSTALLER_IDENTITY="${INSTALLER_IDENTITY:-Developer ID Installer: Paul McKinney (${TEAM_ID})}"
# The profile belongs to the Apple team, so BitSquash shares it with Project Notes.
NOTARIZE_KEYCHAIN_PROFILE="${NOTARIZE_KEYCHAIN_PROFILE:-ProjectNotes-Notarize}"
QT_MACOS="${QT_MACOS:-$HOME/Qt/6.11.1/macos}"

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
PROJECT_ROOT="$(cd "${SCRIPT_DIR}/../.." && pwd)"
WORK_DIR="${PROJECT_ROOT}/build/installer"
BUILD_DIR="${BITSQUASH_BUILD_DIR:-${WORK_DIR}/app}"
STAGING_DIR="${WORK_DIR}/staging"
OUTPUT_DIR="${WORK_DIR}/output"
VERSION="$(sed -n 's/^project(BitSquash VERSION \([0-9.]*\).*/\1/p' "${PROJECT_ROOT}/CMakeLists.txt")"
FEED="https://github.com/kestermckinney/BitSquash/releases/latest/download/update.json"

log() { echo "[$(date '+%H:%M:%S')] $*"; }
die() { echo "ERROR: $*" >&2; exit 1; }

DO_SIGN=false; DO_NOTARIZE=false; DO_DMG=false; DO_BUILD=true
for arg in "$@"; do
    case "${arg}" in
        --sign)       DO_SIGN=true ;;
        --notarize)   DO_SIGN=true; DO_NOTARIZE=true ;;
        --dmg)        DO_DMG=true ;;
        --all)        DO_SIGN=true; DO_NOTARIZE=true; DO_DMG=true ;;
        --skip-build) DO_BUILD=false ;;
        *)            die "Unknown option: ${arg}" ;;
    esac
done

[[ -n "${VERSION}" ]] || die "Could not read the version from CMakeLists.txt."
[[ -x "${QT_MACOS}/bin/qt-cmake" ]] || die "No Qt kit in ${QT_MACOS}. Set QT_MACOS."
for module in QtWebEngineCore QtPdf; do
    [[ -d "${QT_MACOS}/lib/${module}.framework" ]] || \
        die "${QT_MACOS} has no ${module}. Add it with the Qt Maintenance Tool, under Extensions."
done

if [[ -n "${NOTARY_API_KEY_PATH:-}" ]]; then
    NOTARY_AUTH=(--key "${NOTARY_API_KEY_PATH}" --key-id "${NOTARY_API_KEY_ID:?}" --issuer "${NOTARY_API_ISSUER:?}")
else
    NOTARY_AUTH=(--keychain-profile "${NOTARIZE_KEYCHAIN_PROFILE}")
fi

# Prints every Mach-O file under $1, deepest path first, so nested code comes
# before the code that contains it.
macho_files() {
    find "$1" -type f -print0 | xargs -0 file | grep "Mach-O" | grep -v "(for architecture" | \
        sed -E 's/:[[:space:]]+Mach-O.*$//' | deepest_first
}

deepest_first() {
    while IFS= read -r item; do printf '%d\t%s\n' "${#item}" "${item}"; done | sort -rn | cut -f2-
}

# True when version $1 is newer than version $2.
version_gt() {
    [[ "$1" != "$2" && "$(printf '%s\n%s\n' "$1" "$2" | sort -V | tail -n 1)" == "$1" ]]
}

# Fails when a binary lacks a processor type, needs a newer macOS, or loads a
# library from outside the app.
check_app() {
    local app="$1" binary name archs arch minimum limit problems=0
    log "Checking processor types, minimum macOS and library paths..."
    minimum="$(/usr/libexec/PlistBuddy -c 'Print :LSMinimumSystemVersion' "${app}/Contents/Info.plist")"
    [[ "${minimum}" == "${MIN_MACOS}" ]] || die "Info.plist asks for macOS ${minimum}, expected ${MIN_MACOS}."
    [[ -x "${app}/Contents/Helpers/7zz" ]] || die "The app has no 7zz helper."
    [[ -d "${app}/Contents/PlugIns/BitSquashShortcuts.appex" ]] || die "The app has no Shortcuts extension."
    while IFS= read -r binary; do
        name="${binary#"${app}/Contents/"}"
        limit="${MIN_MACOS}"
        # macOS ignores this extension before macOS 15. The rest of the app does not need it.
        [[ "${name}" == PlugIns/BitSquashShortcuts.appex/* ]] && limit="15.0"
        archs="$(lipo -archs "${binary}")"
        for arch in "${ARCHS[@]}"; do
            if ! grep -qw "${arch}" <<< "${archs}"; then
                echo "  not built for ${arch}: ${name}"; problems=$((problems + 1)); continue
            fi
            minimum="$(vtool -arch "${arch}" -show-build "${binary}" 2>/dev/null | awk '/minos|^ *version/ { print $2; exit }')"
            if [[ -n "${minimum}" ]] && version_gt "${minimum}" "${limit}"; then
                echo "  ${arch} needs macOS ${minimum}: ${name}"; problems=$((problems + 1))
            fi
        done
        # Only indented lines name libraries. The others are headings with the path of the file itself.
        if otool -L "${binary}" | grep -E "^[[:space:]]" | grep -E "/opt/homebrew/|/usr/local/|${HOME}/"; then
            echo "  loads a library from outside the app: ${name}"; problems=$((problems + 1))
        fi
    done < <(macho_files "${app}/Contents")
    [[ ${problems} -eq 0 ]] || die "${problems} problem(s) in the app, listed above."
}

sign() { codesign --force --sign "${SIGN_IDENTITY}" --options runtime --timestamp "$@" 2>&1 | { grep -v "replacing existing signature" || true; }; }

# Signs every binary, then seals the bundles from the inside out. The
# extensions and the web engine keep their own entitlements.
sign_app() {
    local app="$1" item signature
    log "Signing $(basename "${app}")..."
    while IFS= read -r item; do sign "${item}"; done < <(macho_files "${app}/Contents")
    while IFS= read -r item; do
        case "${item}" in
            *.appex) sign --entitlements "${PROJECT_ROOT}/extensions/macos/Sandbox.entitlements" "${item}" ;;
            */QtWebEngineProcess.app)
                sign --entitlements "${QT_MACOS}/lib/QtWebEngineCore.framework/Helpers/QtWebEngineProcess.app/Contents/Resources/QtWebEngineProcess.entitlements" "${item}" ;;
            *) sign "${item}" ;;
        esac
    done < <(find "${app}/Contents" -type d \( -name "*.framework" -o -name "*.app" -o -name "*.appex" \) | deepest_first)
    sign "${app}"
    codesign --verify --deep --strict "${app}"
    # Notarization rejects any binary without these.
    while IFS= read -r item; do
        signature="$(codesign -dvv "${item}" 2>&1)"
        [[ "${signature}" == *"TeamIdentifier=${TEAM_ID}"* ]] || die "Not signed by ${TEAM_ID}: ${item}"
        [[ "${signature}" == *"(runtime)"* ]] || die "No hardened runtime: ${item}"
    done < <(macho_files "${app}/Contents")
}

notarize() {
    log "Notarizing $(basename "$1")..."
    # notarytool can exit with 0 for a rejected file, so read the status.
    local result
    result="$(xcrun notarytool submit "$1" "${NOTARY_AUTH[@]}" --wait 2>&1 | tee /dev/stderr)"
    if ! grep -q "status: Accepted" <<< "${result}"; then
        xcrun notarytool log "$(awk '/  id:/ { print $2; exit }' <<< "${result}")" "${NOTARY_AUTH[@]}" >&2 || true
        die "Apple did not accept $(basename "$1")."
    fi
    xcrun stapler staple "$1"
    xcrun stapler validate "$1"
}

log "=== BitSquash ${VERSION} installer ==="
if [[ "${DO_BUILD}" == true ]]; then
    "${QT_MACOS}/bin/qt-cmake" -S "${PROJECT_ROOT}" -B "${BUILD_DIR}" -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="${MIN_MACOS}" \
        "-DCMAKE_OSX_ARCHITECTURES=$(IFS=';'; echo "${ARCHS[*]}")" \
        -DBITSQUASH_FETCH_7ZIP=ON \
        -DBITSQUASH_RELEASE_FEED="${FEED}"
    cmake --build "${BUILD_DIR}" --target BitSquash bitsquash-app-extensions
fi
SOURCE_APP="${BUILD_DIR}/bin/BitSquash.app"
[[ -d "${SOURCE_APP}" ]] || die "No app in ${SOURCE_APP}. Run without --skip-build."

# ditto keeps the bundle structure and extended attributes.
rm -rf "${STAGING_DIR}" "${OUTPUT_DIR}"
mkdir -p "${STAGING_DIR}/root" "${OUTPUT_DIR}"
APP="${STAGING_DIR}/root/BitSquash.app"
ditto "${SOURCE_APP}" "${APP}"

log "Adding the Qt libraries..."
# The extensions do not use Qt, and macdeployqt mistakes their files for Qt plugins.
mv "${APP}/Contents/PlugIns" "${STAGING_DIR}/extensions"
"${QT_MACOS}/bin/macdeployqt" "${APP}" -executable="${APP}/Contents/Helpers/bitsquash" -verbose=1
ditto "${STAGING_DIR}/extensions" "${APP}/Contents/PlugIns"
check_app "${APP}"
if [[ "${DO_SIGN}" == true ]]; then
    sign_app "${APP}"
else
    # macdeployqt changes binaries, and Apple silicon refuses broken signatures.
    codesign --force --sign - "${APP}"
fi

log "Building the package..."
pkgbuild --root "${STAGING_DIR}/root" \
    --component-plist "${SCRIPT_DIR}/BitSquash-component.plist" \
    --identifier "${BUNDLE_ID}" \
    --version "${VERSION}" \
    --install-location "/Applications" \
    "${STAGING_DIR}/BitSquash.pkg"
sed "s/@VERSION@/${VERSION}/g" "${SCRIPT_DIR}/distribution.xml" > "${STAGING_DIR}/distribution.xml"
ditto "${SCRIPT_DIR}/resources" "${STAGING_DIR}/resources"
# The installer shows the same license file that the repository has.
cp "${PROJECT_ROOT}/LICENSE" "${STAGING_DIR}/resources/LICENSE.txt"
PACKAGE="${OUTPUT_DIR}/BitSquash-${VERSION}-macOS.pkg"
SIGN_PACKAGE=()
[[ "${DO_SIGN}" == true ]] && SIGN_PACKAGE=(--sign "${INSTALLER_IDENTITY}" --timestamp)
productbuild --distribution "${STAGING_DIR}/distribution.xml" \
    --package-path "${STAGING_DIR}" \
    --resources "${STAGING_DIR}/resources" \
    ${SIGN_PACKAGE[@]+"${SIGN_PACKAGE[@]}"} \
    "${PACKAGE}"
[[ "${DO_NOTARIZE}" == true ]] && notarize "${PACKAGE}"

if [[ "${DO_DMG}" == true ]]; then
    log "Building the disk image..."
    IMAGE="${OUTPUT_DIR}/BitSquash-${VERSION}-macOS.dmg"
    mkdir -p "${STAGING_DIR}/dmg"
    cp "${PACKAGE}" "${STAGING_DIR}/dmg/"
    # hdiutil can estimate too small a size, and the copy then fails.
    hdiutil create -volname "BitSquash ${VERSION}" -srcfolder "${STAGING_DIR}/dmg" \
        -size "$(( $(du -sm "${STAGING_DIR}/dmg" | cut -f1) * 12 / 10 + 20 ))m" \
        -fs HFS+ -format UDZO -ov "${IMAGE}"
    [[ "${DO_SIGN}" == true ]] && codesign --sign "${SIGN_IDENTITY}" --timestamp "${IMAGE}"
    [[ "${DO_NOTARIZE}" == true ]] && notarize "${IMAGE}"
fi

log "=== Done ==="
ls -lh "${OUTPUT_DIR}"
