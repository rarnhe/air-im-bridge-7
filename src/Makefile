ifeq ($(IMAGENT_IN_SANDBOX),1)
TARGET := iphone:clang:11.4:7.0
ARCHS := arm64
FINALPACKAGE := 1
PACKAGE_VERSION := 1.0.0

include $(THEOS)/makefiles/common.mk

APPLICATION_NAME = ImagentBridge
ImagentBridge_FILES = main.m
ImagentBridge_FRAMEWORKS = UIKit Foundation AudioToolbox
ImagentBridge_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations

SUBPROJECTS += daemon tweak bulletin message

include $(THEOS_MAKE_PATH)/application.mk
include $(THEOS_MAKE_PATH)/aggregate.mk

after-stage::
	mkdir -p "$(THEOS_STAGING_DIR)/Library/LaunchDaemons"
	cp -f "$(THEOS_PROJECT_DIR)/com.local.messagebulletindaemon.plist" "$(THEOS_STAGING_DIR)/Library/LaunchDaemons/com.local.messagebulletindaemon.plist"
	chmod 0644 "$(THEOS_STAGING_DIR)/Library/LaunchDaemons/com.local.messagebulletindaemon.plist"
else
.PHONY: all package stage clean

all package stage:
	@bash "$(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../scripts/build.sh)"

clean:
	@rm -rf /tmp/imagent-build "$(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../packages)"
endif
