TARGET := iphone:clang:11.4:7.0
ARCHS := arm64

include $(THEOS)/makefiles/common.mk

BUNDLE_NAME = MessageBulletin
MessageBulletin_INSTALL_PATH = /System/Library/BulletinBoardPlugins
MessageBulletin_FILES = MessageBulletinDataProvider.m
MessageBulletin_INFO_PLIST = Info.plist
MessageBulletin_DYNAMIC_LIBRARY = NO
MessageBulletin_FRAMEWORKS = Foundation UIKit CoreGraphics
MessageBulletin_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations
MessageBulletin_LDFLAGS = -bundle -Wl,-undefined,dynamic_lookup

include $(THEOS_MAKE_PATH)/bundle.mk

after-MessageBulletin-stage::
	mkdir -p "$(THEOS_STAGING_DIR)$(MessageBulletin_INSTALL_PATH)/$(BUNDLE_NAME).bundle"
	cp -f Info.plist "$(THEOS_STAGING_DIR)$(MessageBulletin_INSTALL_PATH)/$(BUNDLE_NAME).bundle/Info.plist"
