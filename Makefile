CXXFLAGS ?= -std=c++17 -Wall -Wextra -Wpedantic -O2
.PHONY: all test
all: build/kv
build/kv: src/main.cpp src/kv_store.cpp include/*.h src/files.h
	mkdir -p build
	$(CXX) $(CXXFLAGS) -Iinclude -pthread $(filter %.cpp,$^) -o $@
build/tests: tests/test.cpp src/kv_store.cpp include/*.h src/files.h
	mkdir -p build
	$(CXX) $(CXXFLAGS) -Iinclude -pthread $(filter %.cpp,$^) -o $@
test: build/tests
	./build/tests
