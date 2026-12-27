#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ge 1 && -n "${1:-}" ]]; then
    REPO_ROOT="$(cd "$1" && pwd)"
else
    SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)"
    REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"
fi

CACHE_DIR="${REPO_ROOT}/.theos-cache"

if [[ -z "${THEOS:-}" ]]; then
    if [[ -d "${HOME}/theos" ]]; then
        export THEOS="${HOME}/theos"
    elif [[ -d "/opt/theos" ]]; then
        export THEOS="/opt/theos"
    else
        export THEOS="${HOME}/theos"
    fi
fi

mkdir -p "${HOME}/.local/bin" "${HOME}/.local/lib"

# In WSL2 NAT mode, inherited 127.0.0.1 / localhost proxy variables point to WSL itself rather than Windows
if grep -qiE "microsoft|wsl" /proc/sys/kernel/osrelease 2>/dev/null; then
    for pvar in http_proxy https_proxy all_proxy HTTP_PROXY HTTPS_PROXY ALL_PROXY; do
        pval="${!pvar:-}"
        if [[ "${pval}" == *"127.0.0.1"* ]] || [[ "${pval}" == *"localhost"* ]]; then
            unset "${pvar}" || true
        fi
    done
fi

# Ubuntu 22.04 / 24.04 WSL2 compatibility shim: prebuilt libLLVM-10.so requires libtinfo.so.5 (NCURSES_TINFO_5.0.19991023)
if ! ldconfig -p 2>/dev/null | grep -q "libtinfo\.so\.5" && [[ ! -s "${HOME}/.local/lib/libtinfo.so.5" ]]; then
    tinfo_tmp="$(mktemp -d)"
    cat > "${tinfo_tmp}/tinfo5.c" << 'CEOF'
int setupterm(const char *term, int filedes, int *errret) { (void)term; (void)filedes; if (errret) *errret = 1; return 0; }
int tigetnum(const char *capname) { (void)capname; return 8; }
void *set_curterm(void *nterm) { return nterm; }
int del_curterm(void *oterm) { (void)oterm; return 0; }
CEOF
    cat > "${tinfo_tmp}/tinfo5.map" << 'MEOF'
NCURSES_TINFO_5.0.19991023 {
  global:
    setupterm;
    tigetnum;
    set_curterm;
    del_curterm;
  local:
    *;
};
MEOF
    sys_cc=""
    for cand in /usr/bin/gcc /usr/bin/cc /usr/bin/clang; do
        if [[ -x "${cand}" ]]; then
            sys_cc="${cand}"
            break
        fi
    done
    if [[ -n "${sys_cc}" ]]; then
        PATH="/usr/bin:/bin" "${sys_cc}" -B/usr/bin -shared -fPIC -O2 "${tinfo_tmp}/tinfo5.c" \
            -Wl,--version-script="${tinfo_tmp}/tinfo5.map" \
            -Wl,-soname,libtinfo.so.5 \
            -o "${HOME}/.local/lib/libtinfo.so.5"
    fi
    rm -rf "${tinfo_tmp}"
fi

export LD_LIBRARY_PATH="${HOME}/.local/lib:${LD_LIBRARY_PATH:-}"
export PATH="${HOME}/.local/bin:${THEOS}/toolchain/linux/iphone/bin:${PATH}"

extract_strip_top() {
    local archive="$1"
    local dest="$2"
    mkdir -p "${dest}"
    tar -xzf "${archive}" -C "${dest}" --strip-components=1
}

# 1. Auto-bootstrap Theos core & vendor submodules from host cache if missing
if [[ ! -f "${THEOS}/makefiles/common.mk" ]] || [[ -z "$(ls -A "${THEOS}/vendor/include" 2>/dev/null || true)" ]] || [[ -z "$(ls -A "${THEOS}/vendor/lib" 2>/dev/null || true)" ]]; then
    if [[ -f "${CACHE_DIR}/theos-master.tar.gz" ]]; then
        echo "[theos] Installing Theos into ${THEOS} from .theos-cache/..."
        mkdir -p "${THEOS}"
        extract_strip_top "${CACHE_DIR}/theos-master.tar.gz" "${THEOS}"
        extract_strip_top "${CACHE_DIR}/theos-headers.tar.gz" "${THEOS}/vendor/include"
        extract_strip_top "${CACHE_DIR}/theos-lib.tar.gz" "${THEOS}/vendor/lib"
        extract_strip_top "${CACHE_DIR}/theos-logos.tar.gz" "${THEOS}/vendor/logos"
        extract_strip_top "${CACHE_DIR}/theos-nic.tar.gz" "${THEOS}/vendor/nic"
        extract_strip_top "${CACHE_DIR}/theos-dm.pl.tar.gz" "${THEOS}/vendor/dm.pl"
    fi
fi

if [[ ! -f "${THEOS}/makefiles/common.mk" ]]; then
    echo "ERROR: Invalid THEOS installation at ${THEOS}. Run 'node scripts/build-ios7.ts' to bootstrap." >&2
    exit 1
fi
if [[ ! -e "${THEOS}/vendor/include/.git" ]]; then
    mkdir -p "${THEOS}/vendor/include/.git"
fi
if [[ ! -e "${THEOS}/vendor/lib/.git" ]]; then
    mkdir -p "${THEOS}/vendor/lib/.git"
fi

# 2. Auto-bootstrap iPhoneOS11.4.sdk
if [[ ! -d "${THEOS}/sdks/iPhoneOS11.4.sdk/System/Library/Frameworks/Foundation.framework" ]]; then
    if [[ -f "${CACHE_DIR}/iPhoneOS11.4.sdk.tar.xz" ]]; then
        echo "[theos] Installing iPhoneOS11.4.sdk into ${THEOS}/sdks/..."
        mkdir -p "${THEOS}/sdks"
        tar -xJf "${CACHE_DIR}/iPhoneOS11.4.sdk.tar.xz" -C "${THEOS}/sdks"
    else
        echo "ERROR: iPhoneOS11.4.sdk missing under ${THEOS}/sdks. Run 'node scripts/build-ios7.ts' to bootstrap." >&2
        exit 1
    fi
fi

# 3. Auto-bootstrap Linux iOS arm64 Clang/ld64 toolchain
if [[ "$(uname -s)" == "Linux" ]]; then
    if [[ ! -x "${THEOS}/toolchain/linux/iphone/bin/arm64-apple-darwin14-ld" ]] && [[ ! -x "${THEOS}/toolchain/linux/iphone/bin/ld" ]]; then
        if [[ -f "${CACHE_DIR}/linux-ios-arm64e-clang-toolchain.tar.lzma" ]]; then
            echo "[theos] Installing Linux iOS arm64 Clang toolchain into ${THEOS}/toolchain/..."
            mkdir -p "${THEOS}/toolchain"
            tar --lzma -xf "${CACHE_DIR}/linux-ios-arm64e-clang-toolchain.tar.lzma" -C "${THEOS}/toolchain"
            if [[ -d "${THEOS}/toolchain/ios-arm64e-clang-toolchain" ]] && [[ ! -d "${THEOS}/toolchain/linux/iphone" ]]; then
                mkdir -p "${THEOS}/toolchain/linux"
                mv "${THEOS}/toolchain/ios-arm64e-clang-toolchain" "${THEOS}/toolchain/linux/iphone"
            fi
        else
            echo "ERROR: Linux iOS Clang toolchain missing under ${THEOS}/toolchain. Run 'node scripts/build-ios7.ts' to bootstrap." >&2
            exit 1
        fi
    fi
fi

# 4. Auto-bootstrap ldid ad-hoc Mach-O code signer
if ! command -v ldid >/dev/null 2>&1; then
    arch="$(uname -m)"
    ldid_src="${CACHE_DIR}/ldid_linux_x86_64"
    if [[ "${arch}" == "aarch64" ]] || [[ "${arch}" == "arm64" ]]; then
        ldid_src="${CACHE_DIR}/ldid_linux_aarch64"
    fi
    if [[ -f "${ldid_src}" ]]; then
        echo "[theos] Installing ldid into ${HOME}/.local/bin/ldid..."
        cp "${ldid_src}" "${HOME}/.local/bin/ldid"
        chmod 0755 "${HOME}/.local/bin/ldid"
    else
        echo "ERROR: ldid not found on PATH or in ${CACHE_DIR}." >&2
        exit 1
    fi
fi

for req_cmd in make zip dpkg-deb; do
    if ! command -v "${req_cmd}" >/dev/null 2>&1; then
        echo "ERROR: Required build tool '${req_cmd}' not found. On Ubuntu/WSL2 run: sudo apt-get update && sudo apt-get install -y make zip unzip dpkg xz-utils" >&2
        exit 1
    fi
done

OUT_DIR="${OUT_DIR:-${REPO_ROOT}/dist}"
BUILD_ROOT="$(mktemp -d /tmp/imbridge-build.XXXXXX)"
trap 'rm -rf "${BUILD_ROOT}"' EXIT

STAGE_SRC="${BUILD_ROOT}/src"
mkdir -p "${STAGE_SRC}" "${OUT_DIR}"

# Copy src/ to out-of-tree build directory so workspace src/ never gets nested .theos/ or obj/ dirs
cp -a "${REPO_ROOT}/src/." "${STAGE_SRC}/"

# Strip any CRLF line endings from Windows checkouts inside the sandbox only
find "${STAGE_SRC}" -type f \( -name "Makefile" -o -name "*.mk" -o -name "*.m" -o -name "*.h" -o -name "*.c" -o -name "*.plist" -o -name "control" -o -name "*.sh" \) -exec sed -i 's/\r$//' {} +

echo "==> Building iOS 7.0 arm64 targets via Theos (THEOS=${THEOS})..."
make -C "${STAGE_SRC}" stage \
    IMBRIDGE_IN_SANDBOX=1 \
    THEOS="${THEOS}" \
    MESSAGES=yes

THEOS_STAGE="${STAGE_SRC}/.theos/_"
if [[ ! -d "${THEOS_STAGE}" ]]; then
    echo "ERROR: Theos staging directory not generated at ${THEOS_STAGE}" >&2
    exit 1
fi

# 1. Package headless .ipa (Payload/IMBridge.app/)
IPA_WORK="${BUILD_ROOT}/ipa_work"
mkdir -p "${IPA_WORK}/Payload"
if [[ ! -d "${THEOS_STAGE}/Applications/IMBridge.app" ]]; then
    echo "ERROR: IMBridge.app missing from staging directory" >&2
    exit 1
fi

cp -a "${THEOS_STAGE}/Applications/IMBridge.app" "${IPA_WORK}/Payload/IMBridge.app"
# Ensure all Resources (Info.plist, Icon-*.png, Icon-On-*.png) are present in the app bundle
cp -a "${STAGE_SRC}/Resources/." "${IPA_WORK}/Payload/IMBridge.app/"
chmod 0755 "${IPA_WORK}/Payload/IMBridge.app/IMBridge"

IPA_PATH="${OUT_DIR}/IMBridge.ipa"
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
chmod 0755 "${DEB_WORK}/usr/local/bin/imbridged"
chmod 0755 "${DEB_WORK}/Library/MobileSubstrate/DynamicLibraries/IMBridgeIM.dylib"
chmod 0644 "${DEB_WORK}/Library/MobileSubstrate/DynamicLibraries/IMBridgeIM.plist"
chmod 0755 "${DEB_WORK}/Library/MobileSubstrate/DynamicLibraries/IMBridgeSpringBoard.dylib"
chmod 0644 "${DEB_WORK}/Library/MobileSubstrate/DynamicLibraries/IMBridgeSpringBoard.plist"
chmod 0755 "${DEB_WORK}/System/Library/BulletinBoardPlugins/IMBridgeBulletin.bundle/IMBridgeBulletin"
chmod 0644 "${DEB_WORK}/System/Library/BulletinBoardPlugins/IMBridgeBulletin.bundle/Info.plist"
chmod 0644 "${DEB_WORK}/Library/LaunchDaemons/com.local.imbridged.plist"

INSTALLED_SIZE="$(du --exclude=DEBIAN -ks "${DEB_WORK}" | cut -f1)"
cp -f "${STAGE_SRC}/control" "${DEB_WORK}/DEBIAN/control"
echo "Installed-Size: ${INSTALLED_SIZE}" >> "${DEB_WORK}/DEBIAN/control"
chmod 0644 "${DEB_WORK}/DEBIAN/control"

cat > "${DEB_WORK}/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"

# Clean up legacy com.local.imagentbridge daemon, dylibs, and bundle before loading new components
launchctl unload /Library/LaunchDaemons/com.local.messagebulletindaemon.plist 2>/dev/null || true
killall -9 message_bulletin_daemon 2>/dev/null || true
rm -f \
    /Library/LaunchDaemons/com.local.messagebulletindaemon.plist \
    /usr/local/bin/message_bulletin_daemon \
    /Library/MobileSubstrate/DynamicLibraries/ImagentTweak.dylib \
    /Library/MobileSubstrate/DynamicLibraries/ImagentTweak.plist \
    /Library/MobileSubstrate/DynamicLibraries/ImagentMessage.dylib \
    /Library/MobileSubstrate/DynamicLibraries/ImagentMessage.plist
rm -rf /System/Library/BulletinBoardPlugins/MessageBulletin.bundle

mkdir -p /var/mobile/Library/IMBridge
if [ ! -f /var/mobile/Library/IMBridge/state ] && [ -f /var/mobile/MessageBridge/.state ]; then
    cp -f /var/mobile/MessageBridge/.state /var/mobile/Library/IMBridge/state 2>/dev/null || true
fi
if [ ! -f /var/mobile/Library/IMBridge/state ]; then
    printf "0" > /var/mobile/Library/IMBridge/state
fi
if [ ! -f /var/mobile/Library/IMBridge/banner.plist ] || ! grep -q "<key>banner</key>" /var/mobile/Library/IMBridge/banner.plist 2>/dev/null || ! grep -q "<key>top_offset_ratio</key>" /var/mobile/Library/IMBridge/banner.plist 2>/dev/null; then
    if [ -f /var/mobile/Library/IMBridge/banner.plist ]; then
        cp -f /var/mobile/Library/IMBridge/banner.plist /var/mobile/Library/IMBridge/banner.plist.bak 2>/dev/null || true
    fi
    cat > /var/mobile/Library/IMBridge/banner.plist <<'PLIST_EOF'
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
  <key>banner</key>
  <dict>
    <key>top_offset_ratio</key>
    <real>0.9</real>
    <key>show_title</key>
    <false/>
    <key>font_size</key>
    <real>15.0</real>
  </dict>
  <key>apps</key>
  <dict>
    <key>com.apple.MobileSMS</key>
    <dict>
      <key>show_title</key>
      <true/>
    </dict>
    <key>com.apple.mobileslideshow</key>
    <dict>
      <key>font_size</key>
      <real>5.0</real>
    </dict>
  </dict>
</dict>
</plist>
PLIST_EOF
fi
rm -rf /var/mobile/MessageBridge

if [ ! -f /var/mobile/Library/IMBridge/banner.json ] || ! grep -q '"top_offset_ratio"' /var/mobile/Library/IMBridge/banner.json 2>/dev/null; then
    cat > /var/mobile/Library/IMBridge/banner.json <<'JSON_EOF'
{
  "banner": {
    "top_offset_ratio": 0.9,
    "show_title": false,
    "font_size": 15.0
  },
  "apps": {
    "com.apple.MobileSMS": {
      "show_title": true
    },
    "com.apple.mobileslideshow": {
      "font_size": 5
    }
  }
}
JSON_EOF
fi

chown -R mobile:mobile /var/mobile/Library/IMBridge 2>/dev/null || true
chmod 0755 /var/mobile/Library/IMBridge 2>/dev/null || true
chmod 0644 /var/mobile/Library/IMBridge/state /var/mobile/Library/IMBridge/banner.plist /var/mobile/Library/IMBridge/banner.json 2>/dev/null || true
chown root:wheel \
    /Library/LaunchDaemons/com.local.imbridged.plist \
    /usr/local/bin/imbridged \
    /Library/MobileSubstrate/DynamicLibraries/IMBridgeIM.dylib \
    /Library/MobileSubstrate/DynamicLibraries/IMBridgeIM.plist \
    /Library/MobileSubstrate/DynamicLibraries/IMBridgeSpringBoard.dylib \
    /Library/MobileSubstrate/DynamicLibraries/IMBridgeSpringBoard.plist 2>/dev/null || true
chown -R root:wheel /System/Library/BulletinBoardPlugins/IMBridgeBulletin.bundle 2>/dev/null || true
chmod 0644 \
    /Library/LaunchDaemons/com.local.imbridged.plist \
    /Library/MobileSubstrate/DynamicLibraries/IMBridgeIM.plist \
    /Library/MobileSubstrate/DynamicLibraries/IMBridgeSpringBoard.plist \
    /System/Library/BulletinBoardPlugins/IMBridgeBulletin.bundle/Info.plist 2>/dev/null || true
chmod 0755 \
    /usr/local/bin/imbridged \
    /Library/MobileSubstrate/DynamicLibraries/IMBridgeIM.dylib \
    /Library/MobileSubstrate/DynamicLibraries/IMBridgeSpringBoard.dylib \
    /System/Library/BulletinBoardPlugins/IMBridgeBulletin.bundle \
    /System/Library/BulletinBoardPlugins/IMBridgeBulletin.bundle/IMBridgeBulletin 2>/dev/null || true
launchctl unload /Library/LaunchDaemons/com.local.imbridged.plist 2>/dev/null || true
launchctl load -w /Library/LaunchDaemons/com.local.imbridged.plist 2>/dev/null || true
killall -9 imagent 2>/dev/null || true
killall -9 MobileSMS 2>/dev/null || true
if [ -z "${CYDIA:-}" ]; then
    killall -9 SpringBoard 2>/dev/null || true
fi
exit 0
EOF
chmod 0755 "${DEB_WORK}/DEBIAN/postinst"

cat > "${DEB_WORK}/DEBIAN/prerm" <<'EOF'
#!/bin/sh
set -e
export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"
launchctl unload /Library/LaunchDaemons/com.local.imbridged.plist 2>/dev/null || true
exit 0
EOF
chmod 0755 "${DEB_WORK}/DEBIAN/prerm"

PKG_NAME="$(awk -F': *' '/^Package:/ {print $2}' "${STAGE_SRC}/control")"
PKG_VER="$(awk -F': *' '/^Version:/ {print $2}' "${STAGE_SRC}/control")"
PKG_ARCH="$(awk -F': *' '/^Architecture:/ {print $2}' "${STAGE_SRC}/control")"
DEB_PATH="${OUT_DIR}/${PKG_NAME}_${PKG_VER}_${PKG_ARCH}.deb"

rm -f "${DEB_PATH}"
if dpkg-deb --help 2>&1 | grep -q -- "--root-owner-group"; then
    dpkg-deb --root-owner-group -Zgzip -b "${DEB_WORK}" "${DEB_PATH}" >/dev/null
elif command -v fakeroot >/dev/null 2>&1; then
    fakeroot dpkg-deb -Zgzip -b "${DEB_WORK}" "${DEB_PATH}" >/dev/null
else
    dpkg-deb -Zgzip -b "${DEB_WORK}" "${DEB_PATH}" >/dev/null
fi
echo "==> Built DEB: ${DEB_PATH}"

cp -f "${REPO_ROOT}/scripts/install-ipa-deb.ts" "${OUT_DIR}/install-ipa-deb.ts"
echo "==> Copied USB installer: ${OUT_DIR}/install-ipa-deb.ts"
