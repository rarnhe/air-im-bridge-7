TARGET := iphone:clang:11.4:7.0
ARCHS := arm64

include $(THEOS)/makefiles/common.mk

BUNDLE_NAME = IMBridgeBulletin
IMBridgeBulletin_INSTALL_PATH = /System/Library/BulletinBoardPlugins
IMBridgeBulletin_FILES = IMBridgeBulletinDataProvider.m
IMBridgeBulletin_INFO_PLIST = Info.plist
IMBridgeBulletin_DYNAMIC_LIBRARY = NO
IMBridgeBulletin_FRAMEWORKS = Foundation UIKit CoreGraphics
IMBridgeBulletin_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations
IMBridgeBulletin_LDFLAGS = -bundle -Wl,-undefined,dynamic_lookup

include $(THEOS_MAKE_PATH)/bundle.mk

after-IMBridgeBulletin-stage::
	mkdir -p "$(THEOS_STAGING_DIR)$(IMBridgeBulletin_INSTALL_PATH)/$(BUNDLE_NAME).bundle"
	cp -f Info.plist "$(THEOS_STAGING_DIR)$(IMBridgeBulletin_INSTALL_PATH)/$(BUNDLE_NAME).bundle/Info.plist"
