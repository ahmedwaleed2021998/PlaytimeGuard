.DEFAULT_GOAL := all

HOST_CC ?= $(shell command -v clang-19 || command -v clang || command -v gcc)
HOST_CXX ?= $(shell command -v clang++-19 || command -v clang++ || command -v g++)
PS4_PAYLOAD_SDK ?= /opt/ps4-payload-sdk
PS4_CC := $(PS4_PAYLOAD_SDK)/bin/orbis-clang
PS4_STRIP := $(PS4_PAYLOAD_SDK)/bin/orbis-strip

SERVICE_COMMON := service/guard_engine.c service/state_io.c service/http_api.c \
                  service/sha256.c service/autoboot.c .deps/cjson/cJSON.c
SERVICE_SOURCES := $(SERVICE_COMMON) service/main.c
SERVICE_PS4_SOURCES := $(SERVICE_SOURCES) service/platform_ps4.c service/ps4_modules.c service/remote.c
SERVICE_HEADERS := service/guard.h service/ps4_modules.h service/remote.h service/sha256.h .deps/cjson/cJSON.h

CPPFLAGS := -D_FILE_OFFSET_BITS=64 -Iservice -I.deps/cjson
CFLAGS := -std=c11 -O2 -g -Wall -Wextra -Werror
HOST_FLAGS := -D_GNU_SOURCE -DPGUARD_DESKTOP

.PHONY: all host test test-service docker-images bootstrap-deps payload payload-ps4 app-test preview pkg clean

all: test payload pkg

build/playtime-guard-host: $(SERVICE_SOURCES) $(SERVICE_HEADERS) Makefile
	@mkdir -p build
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(HOST_FLAGS) $(SERVICE_SOURCES) -o $@ -lpthread

build/test_guard_engine: tests/test_guard_engine.c $(SERVICE_COMMON) $(SERVICE_HEADERS) Makefile
	@mkdir -p build
	$(HOST_CC) $(CPPFLAGS) $(CFLAGS) $(HOST_FLAGS) -fsanitize=undefined -fsanitize-undefined-trap-on-error \
		tests/test_guard_engine.c $(SERVICE_COMMON) -o $@ -lpthread

host: build/playtime-guard-host

test-service: build/playtime-guard-host build/test_guard_engine
	./build/test_guard_engine
	python3 tests/test_service_integration.py build/playtime-guard-host

payload-ps4: build/playtime_guard.elf

UID_GID := $(shell id -u):$(shell id -g)
PS4_SDK_IMAGE ?= ps4-payload-sdk
APP_BUILD_IMAGE ?= ps4-app-build

docker-images:
	docker build -t $(PS4_SDK_IMAGE) -f docker/Dockerfile.payload-sdk docker
	docker build -t $(APP_BUILD_IMAGE) -f docker/Dockerfile.app-build docker

bootstrap-deps:
	docker run --rm --user $(UID_GID) --cpus 2 --memory 6g -v "$(CURDIR):/work" -w /work/app $(APP_BUILD_IMAGE) bash -c 'bash tools/setup-orbis-toolchain.sh && bash tools/setup-test-dependencies.sh'

payload:
	docker run --rm --user $(UID_GID) --cpus 2 --memory 6g --network none -v "$(CURDIR):/work" -w /work $(PS4_SDK_IMAGE) payload-ps4

build/playtime_guard_starter.elf: service/starter_main.c Makefile
	@mkdir -p build
	$(PS4_CC) $(CPPFLAGS) $(CFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections \
		service/starter_main.c -o $@
	$(PS4_STRIP) --strip-unneeded $@

build/playtime_guard_runtime.elf: $(SERVICE_PS4_SOURCES) $(SERVICE_HEADERS) Makefile
	@mkdir -p build
	$(PS4_CC) $(CPPFLAGS) $(CFLAGS) -ffunction-sections -fdata-sections -Wl,--gc-sections \
		$(SERVICE_PS4_SOURCES) -o $@ -lpthread
	$(PS4_STRIP) --strip-unneeded $@

build/playtime_guard.elf: $(SERVICE_PS4_SOURCES) service/embed_images.c \
                          build/playtime_guard_runtime.elf build/playtime_guard_starter.elf \
                          .deps/elfldr/elfldr.elf $(SERVICE_HEADERS) Makefile
	@mkdir -p build
	$(PS4_CC) $(CPPFLAGS) $(CFLAGS) -DPGUARD_EMBED_IMAGES -ffunction-sections -fdata-sections \
		-Wl,--gc-sections $(SERVICE_PS4_SOURCES) service/embed_images.c -o $@ -lpthread
	$(PS4_STRIP) --strip-unneeded $@
	@! $(PS4_PAYLOAD_SDK)/bin/orbis-nm -D -u $@ | grep -qE "localtime_s|gmtime_s" || { \
		echo "$@ unexpectedly imports *_s time symbol"; exit 1; }
	@bytes=$$(wc -c < $@); test "$$bytes" -le 4194304 || { echo "$@ too large: $$bytes"; exit 1; }

pkg: payload
	docker run --rm --user $(UID_GID) --cpus 2 --memory 6g --network none -v "$(CURDIR):/work" -w /work/app -e BUILD_JOBS=2 $(APP_BUILD_IMAGE) make pkg
	cp -f app/dist/UP9000-PTGD00001_00-PLAYTIMEGUARD001.pkg build/PlaytimeGuard-PS4.pkg

app-test:
	docker run --rm --user $(UID_GID) --cpus 2 --memory 6g --network none -v "$(CURDIR):/work" -w /work/app $(APP_BUILD_IMAGE) make test

preview:
	docker run --rm --user $(UID_GID) --cpus 2 --memory 6g --network none -v "$(CURDIR):/work" -w /work/app $(APP_BUILD_IMAGE) make preview

test: test-service app-test

clean:
	rm -rf build app/build app/dist
