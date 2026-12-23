CC     ?= cc
CFLAGS ?= -O1 -g -fsanitize=address,undefined
WARN    = -Wall -Wextra -Wpedantic -Wshadow -Wformat=2 -Wno-format-nonliteral

test:
	@mkdir -p build
	$(CC) -D_GNU_SOURCE -std=c11 $(WARN) $(CFLAGS) -o build/test tests/test.c -lm
	./build/test
	sh tests/themes.sh
	sh tests/updates.sh

clean:
	rm -rf build

.PHONY: test clean
