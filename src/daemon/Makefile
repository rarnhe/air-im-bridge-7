TARGET ?= iphone:clang:11.4:7.0
ARCHS ?= arm64

include $(THEOS)/makefiles/common.mk

TOOL_NAME = airimessage7d
airimessage7d_FILES = main.m
airimessage7d_FRAMEWORKS = Foundation JavaScriptCore
airimessage7d_CFLAGS = -I. -fno-exceptions -Wno-expansion-to-defined -Wno-deprecated-declarations
airimessage7d_OBJCFLAGS = -fobjc-arc -fno-objc-exceptions -fno-threadsafe-statics
airimessage7d_CODESIGN_FLAGS = -Sentitlements.plist
airimessage7d_INSTALL_PATH = /usr/local/bin

include $(THEOS_MAKE_PATH)/tool.mk
