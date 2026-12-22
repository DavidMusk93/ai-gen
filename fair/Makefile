CC ?= cc
CFLAGS ?= -O2 -g -std=c11 -DNDEBUG -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror
INC := -Iinclude
CORE := src/aigen_raw_source.c src/aigen_tsv_sink.c
HEADERS := include/aigen_raw_source.h include/aigen_tsv_sink.h
BENCH := src/aigen_fair_bench.c
PYTHON ?= python3

.PHONY: all test release clean

all: build/aigen_fair_bench build/test_raw

build:
	@mkdir -p build

build/aigen_fair_bench: $(CORE) $(BENCH) $(HEADERS) | build
	$(CC) $(CFLAGS) $(INC) $(CORE) $(BENCH) -o $@

build/test_raw: $(CORE) tests/test_raw.c $(HEADERS) | build
	$(CC) $(CFLAGS) $(INC) $(CORE) tests/test_raw.c -o $@

test: build/test_raw build/aigen_fair_bench
	./build/test_raw
	$(PYTHON) tests/test_fair_tools.py

release: $(CORE) $(BENCH) $(HEADERS) | build
	$(CC) $(CFLAGS) $(INC) $(CORE) $(BENCH) -o build/aigen_fair_bench

clean:
	rm -rf build
