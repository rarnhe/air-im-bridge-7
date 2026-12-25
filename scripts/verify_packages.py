#!/usr/bin/env python3
"""Verify Track 2 outputs (.ipa and .deb), arm64 Mach-O headers, plists, icons, and flat src/ rules."""

import os
import plistlib
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
PACKAGES_DIR = os.path.join(REPO_ROOT, "packages")
IPA_PATH = os.path.join(PACKAGES_DIR, "ImagentBridge.ipa")
DEB_PATH = os.path.join(PACKAGES_DIR, "com.local.imagentbridge_1.0.0_iphoneos-arm.deb")

MH_MAGIC_64 = 0xFEEDFACF
CPU_TYPE_ARM64 = 0x0100000C
MH_EXECUTE = 0x2
MH_DYLIB = 0x6
MH_BUNDLE = 0x8
LC_VERSION_MIN_IPHONEOS = 0x25
LC_BUILD_VERSION = 0x32

EXPECTED_ICONS = {
    "Icon-76@2x.png": (152, 152),
    "Icon-76.png": (76, 76),
    "Icon-60@2x.png": (120, 120),
    "Icon-Small-40@2x.png": (80, 80),
    "Icon-Small-40.png": (40, 40),
    "Icon-On-76@2x.png": (152, 152),
    "Icon-On-76.png": (76, 76),
    "Icon-On-60@2x.png": (120, 120),
    "Icon-On-Small-40@2x.png": (80, 80),
    "Icon-On-Small-40.png": (40, 40),
}


def parse_png_dimensions(data: bytes):
    assert len(data) >= 24 and data[:8] == b"\x89PNG\r\n\x1a\n", "Invalid PNG signature"
    chunk_len, chunk_type = struct.unpack(">I4s", data[8:16])
    assert chunk_type == b"IHDR" and chunk_len >= 13, "Missing PNG IHDR chunk"
    width, height = struct.unpack(">II", data[16:24])
    return width, height


def verify_arm64_macho(path: str, expected_filetypes, label: str):
    assert os.path.isfile(path), f"Missing Mach-O binary for {label}: {path}"
    with open(path, "rb") as f:
        data = f.read()
    assert len(data) >= 32, f"Binary too small for {label}"

    magic, cputype, _cpusubtype, filetype, ncmds, _sizeofcmds, _flags, _reserved = struct.unpack(
        "<IIIIIIII", data[:32]
    )
    assert magic == MH_MAGIC_64, f"{label}: expected MH_MAGIC_64 (0xFEEDFACF), got 0x{magic:08X}"
    assert cputype == CPU_TYPE_ARM64, f"{label}: expected CPU_TYPE_ARM64 (0x0100000C), got 0x{cputype:08X}"
    assert filetype in expected_filetypes, (
        f"{label}: unexpected Mach-O filetype 0x{filetype:X}, expected one of {expected_filetypes}"
    )

    # Check minimum iOS deployment target == 7.0 (0x00070000)
    offset = 32
    min_ios_version = None
    for _ in range(ncmds):
        if offset + 8 > len(data):
            break
        cmd, cmdsize = struct.unpack("<II", data[offset : offset + 8])
        if cmd == LC_VERSION_MIN_IPHONEOS and cmdsize >= 16:
            version, _sdk = struct.unpack("<II", data[offset + 8 : offset + 16])
            min_ios_version = version
        elif cmd == LC_BUILD_VERSION and cmdsize >= 24:
            _platform, minos, _sdk, _ntools = struct.unpack("<IIII", data[offset + 8 : offset + 24])
            min_ios_version = minos
        offset += cmdsize

    assert min_ios_version is not None, f"{label}: missing iOS min version load command"
    major = (min_ios_version >> 16) & 0xFFFF
    minor = (min_ios_version >> 8) & 0xFF
    assert (major, minor) == (7, 0), f"{label}: expected deployment target iOS 7.0, got {major}.{minor}"
    print(f"  [OK] {label}: 64-bit Mach-O arm64 (filetype=0x{filetype:X}, minOS={major}.{minor})")


def verify_ipa():
    print(f"==> Verifying IPA: {IPA_PATH}")
    assert os.path.isfile(IPA_PATH), f"IPA not found at {IPA_PATH}"
    tmp_dir = tempfile.mkdtemp(prefix="verify_ipa_")
    try:
        with zipfile.ZipFile(IPA_PATH, "r") as zf:
            zf.extractall(tmp_dir)

        app_dir = os.path.join(tmp_dir, "Payload", "ImagentBridge.app")
        assert os.path.isdir(app_dir), "Payload/ImagentBridge.app directory missing inside IPA"

        exe_path = os.path.join(app_dir, "ImagentBridge")
        verify_arm64_macho(exe_path, (MH_EXECUTE,), "ImagentBridge.app/ImagentBridge")

        info_path = os.path.join(app_dir, "Info.plist")
        assert os.path.isfile(info_path), "Payload/ImagentBridge.app/Info.plist missing"
        with open(info_path, "rb") as f:
            info = plistlib.load(f)
        assert info.get("CFBundleIdentifier") == "com.local.imagentbridge"
        assert info.get("CFBundleExecutable") == "ImagentBridge"
        assert info.get("MinimumOSVersion") == "7.0"
        assert info.get("UIApplicationExitsOnSuspend") is True

        for icon_name, expected_dim in EXPECTED_ICONS.items():
            icon_path = os.path.join(app_dir, icon_name)
            assert os.path.isfile(icon_path), f"Missing icon in IPA: {icon_name}"
            with open(icon_path, "rb") as f:
                dims = parse_png_dimensions(f.read())
            assert dims == expected_dim, f"{icon_name}: expected {expected_dim}, got {dims}"
        print(f"  [OK] IPA Info.plist and all {len(EXPECTED_ICONS)} icons verified.")
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


def verify_deb():
    print(f"==> Verifying DEB: {DEB_PATH}")
    assert os.path.isfile(DEB_PATH), f"DEB not found at {DEB_PATH}"
    tmp_dir = tempfile.mkdtemp(prefix="verify_deb_")
    try:
        ctrl_dir = os.path.join(tmp_dir, "DEBIAN")
        data_dir = os.path.join(tmp_dir, "data")
        os.makedirs(ctrl_dir, exist_ok=True)
        os.makedirs(data_dir, exist_ok=True)

        subprocess.run(["dpkg-deb", "-e", DEB_PATH, ctrl_dir], check=True)
        subprocess.run(["dpkg-deb", "-x", DEB_PATH, data_dir], check=True)

        control_file = os.path.join(ctrl_dir, "control")
        assert os.path.isfile(control_file), "DEBIAN/control missing in DEB"
        with open(control_file, "r", encoding="utf-8") as f:
            ctrl_text = f.read()
        assert "Package: com.local.imagentbridge" in ctrl_text
        assert "Architecture: iphoneos-arm" in ctrl_text

        # Check all 5 required components
        msg_dylib = os.path.join(
            data_dir, "Library", "MobileSubstrate", "DynamicLibraries", "ImagentMessage.dylib"
        )
        msg_plist = os.path.join(
            data_dir, "Library", "MobileSubstrate", "DynamicLibraries", "ImagentMessage.plist"
        )
        tweak_dylib = os.path.join(
            data_dir, "Library", "MobileSubstrate", "DynamicLibraries", "ImagentTweak.dylib"
        )
        tweak_plist = os.path.join(
            data_dir, "Library", "MobileSubstrate", "DynamicLibraries", "ImagentTweak.plist"
        )
        bb_bin = os.path.join(
            data_dir,
            "System",
            "Library",
            "BulletinBoardPlugins",
            "MessageBulletin.bundle",
            "MessageBulletin",
        )
        bb_plist = os.path.join(
            data_dir,
            "System",
            "Library",
            "BulletinBoardPlugins",
            "MessageBulletin.bundle",
            "Info.plist",
        )
        daemon_bin = os.path.join(data_dir, "usr", "local", "bin", "message_bulletin_daemon")
        ld_plist = os.path.join(
            data_dir, "Library", "LaunchDaemons", "com.local.messagebulletindaemon.plist"
        )

        verify_arm64_macho(msg_dylib, (MH_DYLIB,), "ImagentMessage.dylib")
        verify_arm64_macho(tweak_dylib, (MH_DYLIB,), "ImagentTweak.dylib")
        verify_arm64_macho(bb_bin, (MH_BUNDLE, MH_DYLIB), "MessageBulletin.bundle/MessageBulletin")
        verify_arm64_macho(daemon_bin, (MH_EXECUTE,), "usr/local/bin/message_bulletin_daemon")

        with open(msg_plist, "rb") as f:
            mp = plistlib.load(f)
        assert "MobileSMS" in mp["Filter"]["Executables"]
        assert "imagent" in mp["Filter"]["Executables"]

        with open(tweak_plist, "rb") as f:
            tp = plistlib.load(f)
        assert "com.apple.springboard" in tp["Filter"]["Bundles"]

        with open(bb_plist, "rb") as f:
            bp = plistlib.load(f)
        assert bp["CFBundleIdentifier"] == "com.local.imagentbridge.bulletin"
        assert bp["NSPrincipalClass"] == "MessageBulletinDataProvider"

        with open(ld_plist, "rb") as f:
            lp = plistlib.load(f)
        assert lp["Label"] == "com.local.messagebulletindaemon"
        assert lp["ProgramArguments"] == ["/usr/local/bin/message_bulletin_daemon"]
        assert lp["RunAtLoad"] is True
        assert lp["KeepAlive"] is True
        print("  [OK] DEB control, plists, and all 4 arm64 Mach-O binaries verified.")
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


def verify_flat_workspace():
    src_dir = os.path.join(REPO_ROOT, "src")
    nested = []
    for root, dirs, _files in os.walk(src_dir):
        rel = os.path.relpath(root, src_dir)
        if rel == ".":
            continue
        for d in dirs:
            nested.append(os.path.join("src", rel, d))
    assert not nested, f"Workspace src/ polluted with nested directories: {nested}"
    print("  [OK] Workspace src/ remains strictly flat (zero mindepth-2 directories).")


def main():
    verify_ipa()
    verify_deb()
    verify_flat_workspace()
    print("[PASS] Track 2 IPA + DEB binary and layout verification succeeded.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
