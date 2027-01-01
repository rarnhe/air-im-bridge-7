include ../manifest.mk
TARGET := iphone:clang:$(SDK_VERSION):$(MIN_IOS)
ARCHS := $(APP_ARCHS)

include $(THEOS)/makefiles/common.mk

TWEAK_NAME = $(TWEAK_ID)
$(TWEAK_ID)_FILES = message_core.c richtext_core.c MessageHook.m IconHook.m TypingIndicator.m
$(TWEAK_ID)_FRAMEWORKS = Foundation UIKit CoreGraphics QuartzCore
$(TWEAK_ID)_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations
$(TWEAK_ID)_LDFLAGS = -Wl,-undefined,dynamic_lookup

include $(THEOS_MAKE_PATH)/tweak.mk
