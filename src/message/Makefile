TARGET := iphone:clang:11.4:7.0
ARCHS := arm64

include $(THEOS)/makefiles/common.mk

TWEAK_NAME = ImagentMessage
ImagentMessage_FILES = message_core.c MessageHook.m
ImagentMessage_FRAMEWORKS = Foundation UIKit CoreGraphics
ImagentMessage_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations
ImagentMessage_LDFLAGS = -Wl,-undefined,dynamic_lookup

include $(THEOS_MAKE_PATH)/tweak.mk
