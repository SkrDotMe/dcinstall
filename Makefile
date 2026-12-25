CC      ?= cc
CFLAGS  ?= -O2 -g
PREFIX  ?= /usr/local
WARN     = -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wno-format-nonliteral
STD      = -D_GNU_SOURCE -std=c11
CHECK    = -O1 -g -fsanitize=address,undefined
# For the tests: with CFLAGS given they are built with it, otherwise with CHECK.
TFLAGS   = $(if $(filter file,$(origin CFLAGS)),$(CHECK),$(CFLAGS))

dcinst: dcinst.c dckit.h
	$(CC) $(STD) $(WARN) $(CFLAGS) $(LDFLAGS) -o $@ dcinst.c

# The parts do not depend on each other: make -j4 test
test: test-dckit test-themes test-updates test-dcinst

test-dckit:
	@mkdir -p build
	$(CC) $(STD) $(WARN) $(TFLAGS) -o build/test tests/test.c -lm
	./build/test

test-themes:
	sh tests/themes.sh

test-updates:
	sh tests/updates.sh

test-dcinst:
	@mkdir -p build
	$(CC) $(STD) $(WARN) $(TFLAGS) -o build/dcinst dcinst.c
	sh tests/dcinst.sh build/dcinst

install: dcinst
	install -Dm755 dcinst $(DESTDIR)$(PREFIX)/bin/dcinst

uninstall:
	rm -f $(DESTDIR)$(PREFIX)/bin/dcinst

clean:
	rm -rf build dcinst

.PHONY: test test-dckit test-themes test-updates test-dcinst install uninstall clean
