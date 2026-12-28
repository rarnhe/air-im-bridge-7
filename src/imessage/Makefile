TARGET := iphone:clang:11.4:7.0
ARCHS := arm64

include $(THEOS)/makefiles/common.mk

TWEAK_NAME = IMBridgeIM
IMBridgeIM_FILES = message_core.c richtext_core.c MessageHook.m
IMBridgeIM_FRAMEWORKS = Foundation UIKit CoreGraphics
IMBridgeIM_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations
IMBridgeIM_LDFLAGS = -Wl,-undefined,dynamic_lookup

include $(THEOS_MAKE_PATH)/tweak.mk
