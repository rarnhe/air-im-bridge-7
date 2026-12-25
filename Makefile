.PHONY: all build package test verify clean

all: build

build package:
	@bash scripts/build.sh

test:
	@$(MAKE) -C tests test

verify: test build
	@python3 scripts/verify_packages.py

clean:
	@$(MAKE) -C tests clean
	@rm -rf /tmp/imagent-build.* packages
