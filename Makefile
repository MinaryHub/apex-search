CXX        := g++
ARCH_FLAGS ?= -march=native
CXXFLAGS   := -std=c++20 -O3 $(ARCH_FLAGS) -DNDEBUG -Wall -Wextra -pthread -Iinclude
ASANFLAGS  := -std=c++20 -O2 $(ARCH_FLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -pthread -Iinclude

BUILD_DIR := build
EXAMPLES  := $(BUILD_DIR)/01_quickstart_static \
             $(BUILD_DIR)/02_hugepage_multithread \
             $(BUILD_DIR)/03_dynamic_lsm_htap \
             $(BUILD_DIR)/04_single_header_minimal

.PHONY: all test test_asan bench bench_ext demo examples single_header clean

all: $(BUILD_DIR)/test_correctness $(BUILD_DIR)/bench_apex $(BUILD_DIR)/bench_extensions $(BUILD_DIR)/apex_probe $(BUILD_DIR)/apex_cli_demo $(EXAMPLES)

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR) results

single_header:
	python3 scripts/generate_single_header.py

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

examples: $(EXAMPLES)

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
