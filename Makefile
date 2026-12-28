CC      ?= cc
CFLAGS  ?= -O2 -g
PREFIX  ?= /usr/local
WARN     = -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wno-format-nonliteral
STD      = -D_GNU_SOURCE -std=c11
CHECK    = -O1 -g -fsanitize=address,undefined
# For the tests: with CFLAGS given they are built with it, otherwise with CHECK.
TFLAGS   = $(if $(filter file,$(origin CFLAGS)),$(CHECK),$(CFLAGS))

# The scripts are put into the program.
dcinstall: dcinstall.c dckit.h scripts/dcsync
	$(CC) $(STD) $(WARN) $(CFLAGS) $(LDFLAGS) -o $@ dcinstall.c

# The parts do not depend on each other: make -j4 test
test: test-kit test-themes test-check test-dcinstall test-dcsync

test-kit:
	@mkdir -p build
	$(CC) $(STD) $(WARN) $(TFLAGS) -o build/test tests/test.c -lm
	./build/test

# Always built again, because the flags may be others than the last time.
build-dcinstall:
	@mkdir -p build
	$(CC) $(STD) $(WARN) $(TFLAGS) -o build/dcinstall dcinstall.c

test-themes: build-dcinstall
	sh tests/themes.sh build/dcinstall

test-check: build-dcinstall
	sh tests/check.sh build/dcinstall

test-dcinstall: build-dcinstall
	sh tests/dcinstall.sh build/dcinstall

# It uses dcboard, dcnotes and dcrss if they are in PATH.
test-dcsync:
	sh tests/dcsync.sh

install: dcinstall
	install -Dm755 dcinstall $(DESTDIR)$(PREFIX)/bin/dcinstall

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/dcinstall

clean:
	rm -rf build dcinstall

.PHONY: test test-dcsync build-dcinstall test-kit test-themes test-check test-dcinstall install uninstall clean
