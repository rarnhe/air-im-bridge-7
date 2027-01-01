TARGET := iphone:clang:11.4:7.0
ARCHS := arm64

include $(THEOS)/makefiles/common.mk

TWEAK_NAME = AirImessage7SpringBoard
AirImessage7SpringBoard_FILES = banner_core.c Tweak.m
AirImessage7SpringBoard_FRAMEWORKS = UIKit Foundation AudioToolbox CoreGraphics QuartzCore
AirImessage7SpringBoard_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations

include $(THEOS_MAKE_PATH)/tweak.mk
