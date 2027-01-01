ifeq ($(AIRIMESSAGE7_IN_SANDBOX),1)
TARGET := iphone:clang:11.4:7.0
ARCHS := arm64
FINALPACKAGE := 1
PACKAGE_VERSION := 1.0.0

include $(THEOS)/makefiles/common.mk

APPLICATION_NAME = AirImessage7
AirImessage7_FILES = main.m
AirImessage7_FRAMEWORKS = UIKit Foundation AudioToolbox
AirImessage7_CFLAGS = -fobjc-arc -fno-objc-exceptions -fno-exceptions -fno-threadsafe-statics -Wno-expansion-to-defined -Wno-deprecated-declarations

SUBPROJECTS += daemon springboard bulletin imessage

include $(THEOS_MAKE_PATH)/application.mk
include $(THEOS_MAKE_PATH)/aggregate.mk

after-stage::
	mkdir -p "$(THEOS_STAGING_DIR)/Library/LaunchDaemons"
	cp -f "$(THEOS_PROJECT_DIR)/com.airimessage7.daemon.plist" "$(THEOS_STAGING_DIR)/Library/LaunchDaemons/com.airimessage7.daemon.plist"
	chmod 0644 "$(THEOS_STAGING_DIR)/Library/LaunchDaemons/com.airimessage7.daemon.plist"
else
.PHONY: all package stage clean

all package stage:
	@bash "$(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../scripts/build.sh)"

clean:
	@rm -rf /tmp/airimessage7-build /tmp/imagent-build "$(abspath $(dir $(lastword $(MAKEFILE_LIST)))/../dist)"
endif
