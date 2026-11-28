CXX ?= clang++
CXXFLAGS := -std=c++20 -O2 -Wall -Wextra -Werror -pedantic -Iinclude
UBSAN_FLAGS := -std=c++20 -O1 -g -Wall -Wextra -Werror -pedantic -fsanitize=undefined -fno-omit-frame-pointer -Iinclude
ASAN_FLAGS := -std=c++20 -O1 -g -Wall -Wextra -Werror -pedantic -fsanitize=address,undefined -fno-omit-frame-pointer -Iinclude

CORE_SRCS := \
	src/crc32.cpp \
	src/bloom_filter.cpp \
	src/memtable.cpp \
	src/wal.cpp \
	src/sstable.cpp \
	src/engine.cpp

CORE_OBJS := $(patsubst src/%.cpp,build/%.o,$(CORE_SRCS))
UNAME_S := $(shell uname -s)

.PHONY: all test test-ubsan test-asan test-san bench cli clean

all: build/lsmkv_cli build/lsmkv_test build/lsmkv_bench

build:
	mkdir -p build

build/%.o: src/%.cpp | build
	$(CXX) $(CXXFLAGS) -c $< -o $@

build/lsmkv_cli: $(CORE_OBJS) src/main_cli.cpp | build
	$(CXX) $(CXXFLAGS) $(CORE_OBJS) src/main_cli.cpp -o $@

build/lsmkv_test: $(CORE_OBJS) tests/test_engine.cpp | build
	$(CXX) $(CXXFLAGS) $(CORE_OBJS) tests/test_engine.cpp -o $@

build/lsmkv_test_ubsan: $(CORE_SRCS) tests/test_engine.cpp | build
	$(CXX) $(UBSAN_FLAGS) $(CORE_SRCS) tests/test_engine.cpp -o $@

build/lsmkv_test_asan: $(CORE_SRCS) tests/test_engine.cpp | build
	$(CXX) $(ASAN_FLAGS) $(CORE_SRCS) tests/test_engine.cpp -o $@

cli: build/lsmkv_cli

test: build/lsmkv_test
	./build/lsmkv_test

test-ubsan: build/lsmkv_test_ubsan
	./build/lsmkv_test_ubsan

test-asan: build/lsmkv_test_asan
	./build/lsmkv_test_asan

test-san:
ifeq ($(UNAME_S),Darwin)
	$(MAKE) test-ubsan
else
	$(MAKE) test-asan
endif

bench: build/lsmkv_bench
	./build/lsmkv_bench

build/lsmkv_bench: $(CORE_OBJS) bench/benchmark.cpp | build
	$(CXX) $(CXXFLAGS) $(CORE_OBJS) bench/benchmark.cpp -o $@

clean:
	rm -rf build
