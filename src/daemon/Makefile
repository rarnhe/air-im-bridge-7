TARGET ?= iphone:clang:11.4:7.0
ARCHS ?= arm64

include $(THEOS)/makefiles/common.mk

TOOL_NAME = message_bulletin_daemon
message_bulletin_daemon_FILES = main.m daemon_core.c
message_bulletin_daemon_FRAMEWORKS = Foundation
message_bulletin_daemon_CFLAGS = -I. -fno-exceptions -Wno-expansion-to-defined -Wno-deprecated-declarations
message_bulletin_daemon_OBJCFLAGS = -fobjc-arc -fno-objc-exceptions -fno-threadsafe-statics
message_bulletin_daemon_CODESIGN_FLAGS = -Sentitlements.plist
message_bulletin_daemon_INSTALL_PATH = /usr/local/bin

include $(THEOS_MAKE_PATH)/tool.mk
