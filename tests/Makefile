CC ?= gcc
CFLAGS := -std=c99 -Wall -Wextra -Werror -O2
OUT_DIR := /tmp/airimessage7_tests

.PHONY: all test clean

all: test

test:
	tr -d "\r" < test_embed.sh | CC="$(CC)" bash -s
	mkdir -p $(OUT_DIR)
	$(CC) $(CFLAGS) -I../src/imessage ../src/imessage/message_core.c test_message_core.c -o $(OUT_DIR)/test_message_core
	$(CC) $(CFLAGS) -I../src/imessage ../src/imessage/richtext_core.c test_richtext_core.c -o $(OUT_DIR)/test_richtext_core
	$(OUT_DIR)/test_message_core
	$(OUT_DIR)/test_richtext_core
	node test_repo_conventions.ts

clean:
	rm -rf $(OUT_DIR)
