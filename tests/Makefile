CC ?= gcc
CFLAGS := -std=c99 -Wall -Wextra -Werror -O2
OUT_DIR := /tmp/airimessage7_tests

.PHONY: all test clean

all: test

test:
	mkdir -p $(OUT_DIR)
	$(CC) $(CFLAGS) -I../src/imessage ../src/imessage/message_core.c test_message_core.c -o $(OUT_DIR)/test_message_core
	$(CC) $(CFLAGS) -I../src/imessage ../src/imessage/richtext_core.c test_richtext_core.c -o $(OUT_DIR)/test_richtext_core
	$(CC) $(CFLAGS) -I../src/springboard ../src/springboard/banner_core.c test_banner_core.c -lm -o $(OUT_DIR)/test_banner_core
	$(CC) $(CFLAGS) -I../src/daemon ../src/daemon/daemon_core.c test_daemon_core.c -pthread -o $(OUT_DIR)/test_daemon_core
	$(OUT_DIR)/test_message_core
	$(OUT_DIR)/test_richtext_core
	$(OUT_DIR)/test_banner_core
	$(OUT_DIR)/test_daemon_core
	node test_repo_conventions.ts

clean:
	rm -rf $(OUT_DIR)
