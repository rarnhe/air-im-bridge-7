TARGET ?= iphone:clang:11.4:7.0
ARCHS ?= arm64

include $(THEOS)/makefiles/common.mk

TOOL_NAME = imbridged
imbridged_FILES = main.m daemon_core.c
imbridged_FRAMEWORKS = Foundation
imbridged_CFLAGS = -I. -fno-exceptions -Wno-expansion-to-defined -Wno-deprecated-declarations
imbridged_OBJCFLAGS = -fobjc-arc -fno-objc-exceptions -fno-threadsafe-statics
imbridged_CODESIGN_FLAGS = -Sentitlements.plist
imbridged_INSTALL_PATH = /usr/local/bin

include $(THEOS_MAKE_PATH)/tool.mk
