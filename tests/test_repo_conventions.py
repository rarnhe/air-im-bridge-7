#!/usr/bin/env python3
import os
import plistlib
import sys

REPO_ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
SRC_DIR = os.path.join(REPO_ROOT, "src")


def assert_flat_src_hierarchy():
    nested_dirs = []
    for root, dirs, _files in os.walk(SRC_DIR):
        rel = os.path.relpath(root, SRC_DIR)
        if rel == ".":
            continue
        for d in dirs:
            nested_dirs.append(os.path.join("src", rel, d))
    assert not nested_dirs, f"Forbidden second-level directories found under src/: {nested_dirs}"


def assert_no_legacy_ref_inclusion():
    forbidden_token = "src" + "_ref"
    check_dirs = [
        os.path.join(SRC_DIR, "bulletin"),
        os.path.join(SRC_DIR, "message"),
        os.path.join(SRC_DIR, "tweak"),
        os.path.join(REPO_ROOT, "tests"),
    ]
    for d in check_dirs:
        if not os.path.isdir(d):
            continue
        for root, _dirs, files in os.walk(d):
            for fname in files:
                fpath = os.path.join(root, fname)
                with open(fpath, "r", encoding="utf-8", errors="ignore") as f:
                    content = f.read()
                assert forbidden_token not in content, f"Forbidden reference to {forbidden_token} in {fpath}"


def read_text(rel_path):
    full = os.path.join(REPO_ROOT, rel_path)
    assert os.path.isfile(full), f"Missing required file: {rel_path}"
    with open(full, "r", encoding="utf-8") as f:
        return f.read()


def read_plist(rel_path):
    full = os.path.join(REPO_ROOT, rel_path)
    assert os.path.isfile(full), f"Missing required plist: {rel_path}"
    with open(full, "rb") as f:
        return plistlib.load(f)


def assert_plists_valid():
    msg_plist = read_plist("src/message/ImagentMessage.plist")
    flt = msg_plist["Filter"]
    assert "MobileSMS" in flt["Executables"], "ImagentMessage.plist must filter MobileSMS"
    assert "imagent" in flt["Executables"], "ImagentMessage.plist must filter imagent"
    assert "com.apple.MobileSMS" in flt["Bundles"], "ImagentMessage.plist must filter com.apple.MobileSMS"

    tweak_plist = read_plist("src/tweak/ImagentTweak.plist")
    assert "com.apple.springboard" in tweak_plist["Filter"]["Bundles"]

    bb_plist = read_plist("src/bulletin/Info.plist")
    assert bb_plist["CFBundleIdentifier"] == "com.local.imagentbridge.bulletin"
    assert bb_plist["NSPrincipalClass"] == "MessageBulletinDataProvider"
    assert bb_plist["CFBundleExecutable"] == "MessageBulletin"


def assert_protocol_alignment():
    msg_h = read_text("src/message/message_core.h")
    msg_m = read_text("src/message/MessageHook.m")
    bb_m = read_text("src/bulletin/MessageBulletinDataProvider.m")
    tweak_m = read_text("src/tweak/Tweak.m")
    bb_mk = read_text("src/bulletin/Makefile")

    # Shared constants across modules
    assert "com.local.imagentbridge" in msg_h
    assert "com.local.imagentbridge" in tweak_m
    assert "com.local.imagentbridge.bulletin" in bb_m
    assert "com.local.imagentbridge.bulletin" in tweak_m

    for darwin_name in [
        "com.local.imagentbridge.toggle",
        "com.local.imagentbridge.start",
        "com.local.imagentbridge.stop",
    ]:
        assert darwin_name in msg_m, f"Missing {darwin_name} in MessageHook.m"
        assert darwin_name in tweak_m, f"Missing {darwin_name} in Tweak.m"

    assert "com.local.imagentbridge.notify" in bb_m
    assert "com.local.imagentbridge.notify" in tweak_m
    assert "com.local.imagentbridge.bbplugin" in bb_m
    assert "com.local.imagentbridge.bbplugin" in tweak_m

    # Port & handle conventions
    assert "8788" in msg_h and "8788" in tweak_m
    assert "8789" in msg_h
    assert "bot@local" in msg_h and ("bot@local" in msg_m or "IMB_BOT_HANDLE" in msg_m)
    assert "FZMessage" in msg_m
    assert "didSendMessage:forChat:style:" in msg_m
    assert "didReceiveMessage:forChat:style:" in msg_m
    assert "sendMessage:toChat:style:account:" in msg_m
    assert "CNFRegWizardController" in msg_m
    assert "IMAccount" in msg_m and "IMDAccount" in msg_m

    # Icon filenames
    for icon_name in ["Icon-76@2x.png", "Icon-76.png", "Icon-60@2x.png", "Icon-On-76@2x.png", "Icon-On-76.png", "Icon-On-60@2x.png"]:
        assert icon_name in tweak_m, f"Missing icon filename {icon_name} in Tweak.m"

    # Bulletin Makefile staging without Resources/ subdir
    assert "/System/Library/BulletinBoardPlugins" in bb_mk
    assert "Info.plist" in bb_mk

    # Tweak bottom banner & keyboard & rotation conventions
    assert "SBBannerContainerView" in tweak_m
    assert "SBBannerContainerViewController" in tweak_m
    assert "UIKeyboardWillShowNotification" in tweak_m
    assert "UIKeyboardWillHideNotification" in tweak_m
    assert "self.bounds" in tweak_m or "container.bounds" in tweak_m


def main():
    assert_flat_src_hierarchy()
    assert_no_legacy_ref_inclusion()
    assert_plists_valid()
    assert_protocol_alignment()
    print("[PASS] test_repo_conventions: all hierarchy, plist, and protocol checks passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
