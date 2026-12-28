TARGET := iphone:clang:11.4:7.0
ARCHS := arm64

include $(THEOS)/makefiles/common.mk

TWEAK_NAME = IMBridgeSpringBoard
IMBridgeSpringBoard_FILES = banner_core.c Tweak.m
IMBridgeSpringBoard_FRAMEWORKS = UIKit Foundation AudioToolbox CoreGraphics QuartzCore
IMBridgeSpringBoard_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations

include $(THEOS_MAKE_PATH)/tweak.mk
