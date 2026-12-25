#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

if [[ -z "${THEOS:-}" ]]; then
    if [[ -d "${HOME}/theos" ]]; then
        export THEOS="${HOME}/theos"
    elif [[ -d "/opt/theos" ]]; then
        export THEOS="/opt/theos"
    else
        echo "ERROR: THEOS not found. Set THEOS=/path/to/theos" >&2
        exit 1
    fi
fi

if [[ ! -f "${THEOS}/makefiles/common.mk" ]]; then
    echo "ERROR: Invalid THEOS installation at ${THEOS}" >&2
    exit 1
fi

OUT_DIR="${OUT_DIR:-${REPO_ROOT}/packages}"
BUILD_ROOT="$(mktemp -d /tmp/imagent-build.XXXXXX)"
trap 'rm -rf "${BUILD_ROOT}"' EXIT

STAGE_SRC="${BUILD_ROOT}/src"
mkdir -p "${STAGE_SRC}" "${OUT_DIR}"

# Copy src/ to out-of-tree build directory so workspace src/ never gets nested .theos/ or obj/ dirs
cp -a "${REPO_ROOT}/src/." "${STAGE_SRC}/"

echo "==> Building iOS 7.0 arm64 targets via Theos (THEOS=${THEOS})..."
make -C "${STAGE_SRC}" stage \
    IMAGENT_IN_SANDBOX=1 \
    THEOS="${THEOS}" \
    MESSAGES=yes

THEOS_STAGE="${STAGE_SRC}/.theos/_"
if [[ ! -d "${THEOS_STAGE}" ]]; then
    echo "ERROR: Theos staging directory not generated at ${THEOS_STAGE}" >&2
    exit 1
fi

# 1. Package headless .ipa (Payload/ImagentBridge.app/)
IPA_WORK="${BUILD_ROOT}/ipa_work"
mkdir -p "${IPA_WORK}/Payload"
if [[ ! -d "${THEOS_STAGE}/Applications/ImagentBridge.app" ]]; then
    echo "ERROR: ImagentBridge.app missing from staging directory" >&2
    exit 1
fi

cp -a "${THEOS_STAGE}/Applications/ImagentBridge.app" "${IPA_WORK}/Payload/ImagentBridge.app"
# Ensure all Resources (Info.plist, Icon-*.png, Icon-On-*.png) are present in the app bundle
cp -a "${STAGE_SRC}/Resources/." "${IPA_WORK}/Payload/ImagentBridge.app/"
chmod 0755 "${IPA_WORK}/Payload/ImagentBridge.app/ImagentBridge"

IPA_PATH="${OUT_DIR}/ImagentBridge.ipa"
rm -f "${IPA_PATH}"
(
    cd "${IPA_WORK}"
    zip -qry "${IPA_PATH}" Payload
)
echo "==> Built IPA: ${IPA_PATH}"

# 2. Package jailbreak .deb (MobileSubstrate tweaks + BulletinBoard bundle + daemon + LaunchDaemon plist)
DEB_WORK="${BUILD_ROOT}/deb_work"
mkdir -p "${DEB_WORK}/DEBIAN"

cp -a "${THEOS_STAGE}/." "${DEB_WORK}/"
rm -rf "${DEB_WORK}/Applications"

# Normalize permissions inside deb staging root
find "${DEB_WORK}" -type d -exec chmod 0755 {} +
chmod 0755 "${DEB_WORK}/usr/local/bin/message_bulletin_daemon"
chmod 0755 "${DEB_WORK}/Library/MobileSubstrate/DynamicLibraries/ImagentMessage.dylib"
chmod 0644 "${DEB_WORK}/Library/MobileSubstrate/DynamicLibraries/ImagentMessage.plist"
chmod 0755 "${DEB_WORK}/Library/MobileSubstrate/DynamicLibraries/ImagentTweak.dylib"
chmod 0644 "${DEB_WORK}/Library/MobileSubstrate/DynamicLibraries/ImagentTweak.plist"
chmod 0755 "${DEB_WORK}/System/Library/BulletinBoardPlugins/MessageBulletin.bundle/MessageBulletin"
chmod 0644 "${DEB_WORK}/System/Library/BulletinBoardPlugins/MessageBulletin.bundle/Info.plist"
chmod 0644 "${DEB_WORK}/Library/LaunchDaemons/com.local.messagebulletindaemon.plist"

INSTALLED_SIZE="$(du --exclude=DEBIAN -ks "${DEB_WORK}" | cut -f1)"
cp -f "${STAGE_SRC}/control" "${DEB_WORK}/DEBIAN/control"
echo "Installed-Size: ${INSTALLED_SIZE}" >> "${DEB_WORK}/DEBIAN/control"
chmod 0644 "${DEB_WORK}/DEBIAN/control"

cat > "${DEB_WORK}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
mkdir -p /var/mobile/MessageBridge
chown -R mobile:mobile /var/mobile/MessageBridge 2>/dev/null || true
chmod 0755 /usr/local/bin/message_bulletin_daemon 2>/dev/null || true
chmod 0644 /Library/LaunchDaemons/com.local.messagebulletindaemon.plist 2>/dev/null || true
if [ -x /bin/launchctl ]; then
    /bin/launchctl unload /Library/LaunchDaemons/com.local.messagebulletindaemon.plist 2>/dev/null || true
    /bin/launchctl load -w /Library/LaunchDaemons/com.local.messagebulletindaemon.plist 2>/dev/null || true
fi
exit 0
EOF
chmod 0755 "${DEB_WORK}/DEBIAN/postinst"

cat > "${DEB_WORK}/DEBIAN/prerm" <<'EOF'
#!/bin/sh
set -e
if [ -x /bin/launchctl ]; then
    /bin/launchctl unload /Library/LaunchDaemons/com.local.messagebulletindaemon.plist 2>/dev/null || true
fi
exit 0
EOF
chmod 0755 "${DEB_WORK}/DEBIAN/prerm"

PKG_NAME="$(awk -F': *' '/^Package:/ {print $2}' "${STAGE_SRC}/control")"
PKG_VER="$(awk -F': *' '/^Version:/ {print $2}' "${STAGE_SRC}/control")"
PKG_ARCH="$(awk -F': *' '/^Architecture:/ {print $2}' "${STAGE_SRC}/control")"
DEB_PATH="${OUT_DIR}/${PKG_NAME}_${PKG_VER}_${PKG_ARCH}.deb"

rm -f "${DEB_PATH}"
fakeroot dpkg-deb -Zgzip -b "${DEB_WORK}" "${DEB_PATH}" >/dev/null
echo "==> Built DEB: ${DEB_PATH}"
