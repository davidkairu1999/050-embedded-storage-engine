CC = clang
PYTHON ?= python3
BUILD ?= build
CFLAGS ?= -std=c17 -O2 -g -Wall -Wextra -Wpedantic -Werror
CPPFLAGS = -D_POSIX_C_SOURCE=200809L -D_DARWIN_C_SOURCE -Iinclude
LDFLAGS ?=

.PHONY: all debug test asan ubsan coverage analyze demo clean
all: $(BUILD)/storage-engine

$(BUILD):
	mkdir -p $@

SOURCES = src/main.c src/db.c src/io.c src/format.c
HEADERS = include/db.h src/internal.h

$(BUILD)/storage-engine: $(SOURCES) $(HEADERS) | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SOURCES) $(LDFLAGS) -o $@

$(BUILD)/db_faults.o: src/db.c $(HEADERS) tests/faults.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -DP100_FAULT_WRAP -include tests/faults.h -c src/db.c -o $@

$(BUILD)/io_faults.o: src/io.c $(HEADERS) tests/faults.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -DP100_FAULT_WRAP -include tests/faults.h -c src/io.c -o $@

$(BUILD)/test_db: tests/test_db.c tests/faults.c tests/faults.h src/format.c $(HEADERS) $(BUILD)/db_faults.o $(BUILD)/io_faults.o
	$(CC) $(CPPFLAGS) $(CFLAGS) tests/test_db.c tests/faults.c src/format.c $(BUILD)/db_faults.o $(BUILD)/io_faults.o $(LDFLAGS) -o $@

debug:
	$(MAKE) BUILD=build/debug CFLAGS='-std=c17 -O0 -g3 -Wall -Wextra -Wpedantic -Werror' all

test: $(BUILD)/storage-engine $(BUILD)/test_db
	$(PYTHON) -c 'import subprocess; subprocess.run(["$(BUILD)/test_db"], check=True, timeout=30)'
	DB_BIN=$(abspath $(BUILD)/storage-engine) $(PYTHON) -m unittest discover -s tests -p 'test_integration.py' -v

asan:
	$(MAKE) BUILD=build/asan CFLAGS='-std=c17 -O1 -g -Wall -Wextra -Wpedantic -Werror -fno-omit-frame-pointer -fsanitize=address' LDFLAGS=-fsanitize=address test

ubsan:
	$(MAKE) BUILD=build/ubsan CFLAGS='-std=c17 -O1 -g -Wall -Wextra -Wpedantic -Werror -fno-omit-frame-pointer -fsanitize=undefined -fno-sanitize-recover=all' LDFLAGS=-fsanitize=undefined test

coverage:
	$(PYTHON) scripts/coverage.py

analyze:
	$(PYTHON) scripts/analyze.py

demo: all
	DB_BIN=$(abspath $(BUILD)/storage-engine) $(PYTHON) tests/demo.py

clean:
	rm -rf build
