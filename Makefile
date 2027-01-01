CXX        := g++
CC         := gcc
AR         := ar
ARCH_FLAGS ?= -march=native
CXXFLAGS   := -std=c++20 -O3 $(ARCH_FLAGS) -DNDEBUG -Wall -Wextra -pthread -Iinclude
ASANFLAGS  := -std=c++20 -O2 $(ARCH_FLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -pthread -Iinclude

BUILD_DIR := build
EXAMPLES  := $(BUILD_DIR)/01_quickstart_static \
             $(BUILD_DIR)/02_hugepage_multithread \
             $(BUILD_DIR)/03_dynamic_lsm_htap \
             $(BUILD_DIR)/04_single_header_minimal \
             $(BUILD_DIR)/05_c_abi_example

.PHONY: all c_lib java_lib csharp_lib python_test all_langs test test_asan bench bench_ext demo examples single_header clean

all: single_header c_lib $(BUILD_DIR)/test_correctness $(BUILD_DIR)/bench_apex $(BUILD_DIR)/bench_extensions $(BUILD_DIR)/apex_probe $(BUILD_DIR)/apex_cli_demo $(EXAMPLES)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR) results

single_header:
	python3 scripts/generate_single_header.py

c_lib: $(BUILD_DIR)/libapex_search.so $(BUILD_DIR)/libapex_search.a

$(BUILD_DIR)/apex_search_c.o: src/apex_search_c.cpp include/apex/apex_search_c.h include/apex/apex_search.hpp include/apex/dynamic_apex.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -fPIC -fvisibility=hidden -c src/apex_search_c.cpp -o $@

$(BUILD_DIR)/libapex_search.so: $(BUILD_DIR)/apex_search_c.o | $(BUILD_DIR)
	$(CXX) -shared -fPIC $(BUILD_DIR)/apex_search_c.o -pthread -o $@

$(BUILD_DIR)/libapex_search.a: $(BUILD_DIR)/apex_search_c.o | $(BUILD_DIR)
	$(AR) rcs $@ $(BUILD_DIR)/apex_search_c.o

$(BUILD_DIR)/test_correctness: tests/test_correctness.cpp include/apex/apex_search.hpp include/apex/dynamic_apex.hpp benchmarks/datasets.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) tests/test_correctness.cpp -o $@

$(BUILD_DIR)/bench_apex: benchmarks/bench_main.cpp include/apex/apex_search.hpp benchmarks/datasets.hpp benchmarks/baselines.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) benchmarks/bench_main.cpp -o $@

$(BUILD_DIR)/bench_extensions: benchmarks/bench_extensions.cpp include/apex/apex_search.hpp include/apex/dynamic_apex.hpp benchmarks/datasets.hpp benchmarks/baselines.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) benchmarks/bench_extensions.cpp -o $@

$(BUILD_DIR)/apex_probe: benchmarks/apex_probe.cpp include/apex/apex_search.hpp benchmarks/datasets.hpp benchmarks/baselines.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) benchmarks/apex_probe.cpp -o $@

$(BUILD_DIR)/apex_cli_demo: demo/apex_cli_demo.cpp include/apex/apex_search.hpp include/apex/dynamic_apex.hpp benchmarks/datasets.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -Ibenchmarks demo/apex_cli_demo.cpp -o $@

$(BUILD_DIR)/01_quickstart_static: examples/01_quickstart_static.cpp include/apex/apex_search.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) examples/01_quickstart_static.cpp -o $@

$(BUILD_DIR)/02_hugepage_multithread: examples/02_hugepage_multithread.cpp include/apex/apex_search.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) examples/02_hugepage_multithread.cpp -o $@

$(BUILD_DIR)/03_dynamic_lsm_htap: examples/03_dynamic_lsm_htap.cpp include/apex/apex_search.hpp include/apex/dynamic_apex.hpp | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) examples/03_dynamic_lsm_htap.cpp -o $@

$(BUILD_DIR)/04_single_header_minimal: examples/04_single_header_minimal.cpp single_include/apex_search_all.hpp | $(BUILD_DIR)
	$(CXX) -std=c++20 -O3 $(ARCH_FLAGS) -DNDEBUG -Wall -Wextra -pthread -Isingle_include examples/04_single_header_minimal.cpp -o $@

$(BUILD_DIR)/05_c_abi_example: examples/05_c_abi_example.c include/apex/apex_search_c.h $(BUILD_DIR)/libapex_search.so | $(BUILD_DIR)
	$(CC) -std=c99 -O3 -Wall -Wextra -Iinclude examples/05_c_abi_example.c -L$(BUILD_DIR) -lapex_search -Wl,-rpath,'$$ORIGIN' -o $@

examples: $(EXAMPLES)

java_lib:
	ARCH_FLAGS="$(ARCH_FLAGS)" bash scripts/build_java.sh

csharp_lib: c_lib
	bash scripts/build_csharp.sh

python_test: c_lib
	PYTHONPATH=python python3 -m unittest discover -s python/tests -v

all_langs: all java_lib csharp_lib python_test
	cd rust && cargo test --release

demo: $(BUILD_DIR)/apex_cli_demo
	./$(BUILD_DIR)/apex_cli_demo

test: $(BUILD_DIR)/test_correctness
	./$(BUILD_DIR)/test_correctness

test_asan: | $(BUILD_DIR)
	$(CXX) $(ASANFLAGS) tests/test_correctness.cpp -o $(BUILD_DIR)/test_asan
	./$(BUILD_DIR)/test_asan
	rm -f $(BUILD_DIR)/test_asan

bench: $(BUILD_DIR)/bench_apex

bench_ext: $(BUILD_DIR)/bench_extensions

clean:
	rm -rf $(BUILD_DIR)
