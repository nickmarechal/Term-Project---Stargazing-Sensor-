# term-project (Dark Sky Monitor) — CS 370
# Every target does what its name says. CLAUDE.md treats a lying target as a bug.

CC := gcc

# _POSIX_C_SOURCE: with -std=c17, the Pi's glibc hides fsync, ftruncate, pread
# and clock_gettime unless this is defined, and -Werror then fails the build.
# macOS shows them anyway, so leaving this out would only break on the Pi.
CFLAGS := -std=c17 -Wall -Wextra -Werror -g -O1 -Isrc -Itests \
          -D_POSIX_C_SOURCE=200809L
# -fno-sanitize-recover: undefined behavior stops the run instead of printing
# a message and carrying on, so `make asan` fails on it like it does on ASan.
SANFLAGS := -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer

# Portable library code (no main), built and tested on macOS and Linux.
# Each side adds files only to its own section (docs/m3-plan.md).

# --- shared (src/common) ---
COMMON_SRC  := src/common/crc32.c src/common/record.c src/common/log.c
COMMON_TSRC := tests/test_crc32.c tests/test_record.c tests/test_log.c
COMMON_HDR  := src/common/crc32.h src/common/record.h src/common/log.h

# --- storage side (src/store, src/dsq) ---
STORE_SRC  := src/store/store.c
STORE_TSRC := tests/test_store.c tests/test_dsq.c
STORE_HDR  := src/store/store.h src/dsq/dump.h
DSQ_LIB    := src/dsq/dump.c
DSQ_SRC    := src/dsq/dsq.c
# Linux only (SOCK_SEQPACKET). Sensor programs link STORE_CLIENT_SRC.
STORE_CLIENT_SRC := src/store/store_client.c
STORE_CLIENT_HDR := src/store/store_client.h
STORED_SRC       := src/store/stored.c
STORE_ITSRC      := tests/itest_stored.c

# --- sensor side (src/sensors; portable parts only) ---
SENSOR_SRC  := src/sensors/convert.c
SENSOR_TSRC := tests/test_convert.c
SENSOR_HDR  := src/sensors/convert.h
# Linux only (<linux/i2c-dev.h>): the I2C layer, the shared daemon loop, and
# one small main per program in build/.
SENSOR_LINUX_SRC := src/sensors/i2c.c src/sensors/chips.c src/sensors/daemon.c
SENSOR_LINUX_HDR := src/sensors/i2c.h src/sensors/chips.h src/sensors/daemon.h
SENSOR_BIN       := build/skyd build/cloudd build/envd build/sensorcheck

# --- analysis (src/analysis; portable). Interfaces are in docs/m4-plan.md. ---
ANALYSIS_SRC  := src/analysis/ephemeris.c src/analysis/features.c src/analysis/statemachine.c \
                 src/analysis/classify.c
# dsq's query commands (Nick); dump.c stays in DSQ_LIB on the storage side.
ANALYSIS_DSQ  := src/dsq/analyze.c src/dsq/status.c
ANALYSIS_TSRC := tests/test_verdict.c tests/test_ephemeris.c tests/test_features.c \
                 tests/test_scenes.c tests/scenes.c tests/test_analyze.c tests/test_statemachine.c \
                 tests/test_classify.c tests/test_status.c
ANALYSIS_HDR  := src/analysis/ephemeris.h src/analysis/features.h src/analysis/verdict.h \
                 tests/data/ephemeris_reference.inc tests/scenes.h src/dsq/analyze.h \
                 src/analysis/statemachine.h src/dsq/status.h

# --- fusiond (src/fusiond; Nick; docs/d3-plan.md). Portable parts only. ---
FUSIOND_SRC  := src/fusiond/tail.c src/fusiond/hub.c
FUSIOND_TSRC := tests/test_tail.c tests/test_hub.c
FUSIOND_HDR  := src/fusiond/tail.h src/fusiond/hub.h

# --- supervisor (src/super; dskyd, mechanism E; docs/d3-plan.md). Portable parts only. ---
SUPER_SRC  := src/super/policy.c
SUPER_TSRC := tests/test_policy.c
SUPER_HDR  := src/super/policy.h

SRC  := $(COMMON_SRC) $(STORE_SRC) $(DSQ_LIB) $(SENSOR_SRC) $(ANALYSIS_SRC) $(ANALYSIS_DSQ) $(FUSIOND_SRC) \
        $(SUPER_SRC)
TSRC := tests/test_main.c $(COMMON_TSRC) $(STORE_TSRC) $(SENSOR_TSRC) $(ANALYSIS_TSRC) $(FUSIOND_TSRC) \
        $(SUPER_TSRC)
HDR  := tests/check.h tests/suites.h $(COMMON_HDR) $(STORE_HDR) $(SENSOR_HDR) $(ANALYSIS_HDR) $(FUSIOND_HDR) \
        $(SUPER_HDR)

TESTBIN := build/test_all

# Programs that need Linux: built, run under asan and valgrind only there.
UNAME := $(shell uname -s)
ifeq ($(UNAME),Linux)
LINUX_BIN  := build/stored build/itest_stored
LINUX_TEST := itest
endif

ifeq ($(UNAME),Linux)
LINUX_BIN += $(SENSOR_BIN)
endif

# fusiond needs classify() (Liam, docs/d3-plan.md). Until src/analysis/classify.c
# exists, fusiond isn't built, so `make all` keeps working on the Pi. When it
# lands, add it to ANALYSIS_SRC.
ifeq ($(UNAME),Linux)
ifneq ($(wildcard src/analysis/classify.c),)
LINUX_BIN += build/fusiond
endif
endif

## all: build the test binary, dsq, mkscene and dskyd (and stored + its integration test on Linux)
all: $(TESTBIN) build/dsq build/mkscene build/dskyd $(LINUX_BIN)

$(TESTBIN): $(SRC) $(TSRC) $(HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) $(SRC) $(TSRC) -o $@ -lm

build/dsq: $(DSQ_SRC) $(DSQ_LIB) $(ANALYSIS_DSQ) $(ANALYSIS_SRC) $(COMMON_SRC) $(STORE_SRC) \
           $(COMMON_HDR) $(STORE_HDR) $(ANALYSIS_HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) $(DSQ_SRC) $(DSQ_LIB) $(ANALYSIS_DSQ) $(ANALYSIS_SRC) $(COMMON_SRC) $(STORE_SRC) -o $@ -lm

# Test tool: writes made-up, SYNTHETIC-labeled nights (tests/scenes.h).
build/mkscene: tools/mkscene.c tests/scenes.c tests/scenes.h $(COMMON_SRC) $(STORE_SRC) $(ANALYSIS_SRC) \
               $(COMMON_HDR) $(STORE_HDR) $(ANALYSIS_HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) tools/mkscene.c tests/scenes.c $(COMMON_SRC) $(STORE_SRC) $(ANALYSIS_SRC) -o $@ -lm

build/fusiond: src/fusiond/fusiond.c $(FUSIOND_SRC) $(ANALYSIS_SRC) $(STORE_CLIENT_SRC) $(STORE_SRC) \
               $(COMMON_SRC) $(FUSIOND_HDR) $(ANALYSIS_HDR) $(STORE_CLIENT_HDR) $(STORE_HDR) $(COMMON_HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) src/fusiond/fusiond.c $(FUSIOND_SRC) $(ANALYSIS_SRC) $(STORE_CLIENT_SRC) $(STORE_SRC) \
	    $(COMMON_SRC) -o $@ -lm

# The supervisor. Portable apart from two #ifdef __linux__ parts (PDEATHSIG, /proc).
build/dskyd: src/super/dskyd.c $(SUPER_SRC) $(STORE_CLIENT_SRC) $(COMMON_SRC) $(SUPER_HDR) $(STORE_CLIENT_HDR) \
             $(COMMON_HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) src/super/dskyd.c $(SUPER_SRC) $(STORE_CLIENT_SRC) $(COMMON_SRC) -o $@

# Test tools for dskyd: one fake child under five names, and the harness.
FAKE_NAMES := stored skyd cloudd envd fusiond
build/fake/stored: tests/fake_child.c
	@mkdir -p build/fake
	$(CC) $(CFLAGS) tests/fake_child.c -o build/fake/stored
	@for n in $(filter-out stored,$(FAKE_NAMES)); do cp build/fake/stored build/fake/$$n; done

build/supertest: tests/supertest.c tests/check.h
	@mkdir -p build
	$(CC) $(CFLAGS) tests/supertest.c -o $@

## supertest: the real dskyd with fake children: restarts, absent, backoff, orderly stop (~20 s)
supertest: build/dskyd build/fake/stored build/supertest
	./build/supertest ./build/dskyd ./build/fake

build/stored: $(STORED_SRC) $(COMMON_SRC) $(STORE_SRC) $(COMMON_HDR) $(STORE_HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) $(STORED_SRC) $(COMMON_SRC) $(STORE_SRC) -o $@

build/itest_stored: $(STORE_ITSRC) $(STORE_CLIENT_SRC) $(COMMON_SRC) $(COMMON_HDR) \
                    $(STORE_HDR) $(STORE_CLIENT_HDR) tests/check.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(STORE_ITSRC) $(STORE_CLIENT_SRC) $(COMMON_SRC) -o $@

$(SENSOR_BIN): build/%: src/sensors/%.c $(SENSOR_LINUX_SRC) $(SENSOR_SRC) $(STORE_CLIENT_SRC) \
               $(COMMON_SRC) $(SENSOR_LINUX_HDR) $(SENSOR_HDR) $(STORE_CLIENT_HDR) $(COMMON_HDR)
	@mkdir -p build
	$(CC) $(CFLAGS) $< $(SENSOR_LINUX_SRC) $(SENSOR_SRC) $(STORE_CLIENT_SRC) $(COMMON_SRC) -o $@

## test: run every test suite
test: $(TESTBIN)
	./$(TESTBIN)

## itest: run the real stored and talk to it over its socket (Linux only)
ifeq ($(UNAME),Linux)
itest: build/stored build/itest_stored
	./build/itest_stored ./build/stored
else
itest:
	@echo "make itest: needs Linux (macOS has no SOCK_SEQPACKET) - run this on the Pi."
endif

## asan: rebuild with AddressSanitizer + UBSan and run the tests (and itest on Linux)
asan: CFLAGS += $(SANFLAGS)
asan: clean test $(LINUX_TEST)

## memcheck: run the tests (and itest, with stored traced too) under valgrind (Linux/Pi only)
memcheck: all
	@if ! command -v valgrind >/dev/null 2>&1; then \
	    echo "make memcheck: valgrind not installed here (expected on macOS - run this on the Pi)."; \
	  else \
	    valgrind --leak-check=full --show-leak-kinds=all --error-exitcode=1 ./$(TESTBIN) && \
	    if [ -n "$(LINUX_BIN)" ]; then \
	      valgrind --leak-check=full --show-leak-kinds=all --error-exitcode=1 \
	        --trace-children=yes --child-silent-after-fork=yes \
	        ./build/itest_stored ./build/stored; \
	    fi; \
	  fi

## soakcheck: 1-hour miniature of the graded 48h soak
soakcheck:
	@echo "make soakcheck: not implemented yet - needs the supervisor and heartbeat logging."
	@echo "Per spec 3.4 this must exercise: startup, hourly heartbeat (liveness/RSS/event counts),"
	@echo "an injected fault with detect-degrade-recover, and an orderly shutdown."

## deploy: rsync the tree to the Pi. usage: make deploy PI=pi@hostname
deploy:
	@if [ -z "$(PI)" ]; then \
	    echo "usage: make deploy PI=pi@hostname"; exit 1; \
	  else \
	    rsync -av --exclude '.git' --exclude 'build' --exclude 'transcripts' ./ $(PI):~/term-project/; \
	  fi

## clean: remove build artifacts
clean:
	rm -rf build

## help: list targets
help:
	@grep -E '^## ' $(MAKEFILE_LIST) | sed 's/^## /  /'

.PHONY: all test itest supertest asan memcheck soakcheck deploy clean help
