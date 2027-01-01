TARGET := iphone:clang:11.4:7.0
ARCHS := arm64

include $(THEOS)/makefiles/common.mk

TWEAK_NAME = AirImessage7IM
AirImessage7IM_FILES = message_core.c richtext_core.c MessageHook.m
AirImessage7IM_FRAMEWORKS = Foundation UIKit CoreGraphics
AirImessage7IM_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations
AirImessage7IM_LDFLAGS = -Wl,-undefined,dynamic_lookup

include $(THEOS_MAKE_PATH)/tweak.mk
