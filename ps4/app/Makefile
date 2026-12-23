# Playtime Guard TV app Makefile
SHELL := /bin/bash
.DEFAULT_GOAL := pkg

GUARD_PAYLOAD ?= ../build/playtime_guard.elf
PAYLOAD_STAGE := build/package-extra
export APP_EXTRA_DIR := $(PAYLOAD_STAGE)

.PHONY: app pkg payload-stage test preview clean

app: payload-stage
	@bash tools/build.sh Folder

pkg: payload-stage
	@bash tools/build.sh Pkg

payload-stage:
	@bash tools/stage-payload.sh "$(GUARD_PAYLOAD)" "$(PAYLOAD_STAGE)"

test:
	@bash tools/build-tests.sh
	@ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
		build/tests/unit_tests --gtest_brief=1

preview:
	@bash tools/preview.sh build/preview/pictures

clean:
	@rm -rf -- build dist
