CXX ?= c++
CXXFLAGS ?= -std=c++20 -O2 -Wall -Wextra -Wpedantic -Wconversion -Wshadow
CPPFLAGS ?= -Iinclude
LDLIBS ?= -pthread
BUILD := build
TEST_BIN := $(BUILD)/voice_rt_tests

.PHONY: all test clean info
all: $(TEST_BIN)
$(BUILD):
	mkdir -p $@
$(TEST_BIN): tests/voice_rt_tests.cpp include/voice_rt/spsc_queue.hpp include/voice_rt/parameter_store.hpp include/voice_rt/render_plan.hpp include/voice_rt/plan_lifecycle.hpp include/voice_rt/audio_backend.hpp include/voice_rt/audio_engine.hpp | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -o $@ $(LDLIBS)
test: $(TEST_BIN)
	./$(TEST_BIN)
info:
	$(CXX) --version
clean:
	rm -rf $(BUILD)
