TARGET := iphone:clang:11.4:7.0
ARCHS := arm64

include $(THEOS)/makefiles/common.mk

BUNDLE_NAME = AirImessage7Bulletin
AirImessage7Bulletin_INSTALL_PATH = /System/Library/BulletinBoardPlugins
AirImessage7Bulletin_FILES = AirImessage7BulletinDataProvider.m
AirImessage7Bulletin_INFO_PLIST = Info.plist
AirImessage7Bulletin_DYNAMIC_LIBRARY = NO
AirImessage7Bulletin_FRAMEWORKS = Foundation UIKit CoreGraphics
AirImessage7Bulletin_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations
AirImessage7Bulletin_LDFLAGS = -bundle -Wl,-undefined,dynamic_lookup

include $(THEOS_MAKE_PATH)/bundle.mk

after-AirImessage7Bulletin-stage::
	mkdir -p "$(THEOS_STAGING_DIR)$(AirImessage7Bulletin_INSTALL_PATH)/$(BUNDLE_NAME).bundle"
	cp -f Info.plist "$(THEOS_STAGING_DIR)$(AirImessage7Bulletin_INSTALL_PATH)/$(BUNDLE_NAME).bundle/Info.plist"
