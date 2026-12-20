CXXFLAGS ?= -std=c++17 -Wall -Wextra -Wpedantic -O2
.PHONY: all test
all: build/kv build/bench build/attendance
build/kv: src/main.cpp src/kv_store.cpp include/*.h src/*.h
	mkdir -p build
	$(CXX) $(CXXFLAGS) -Iinclude -pthread $(filter %.cpp,$^) -o $@
build/bench: src/benchmark.cpp src/kv_store.cpp include/*.h src/*.h
	mkdir -p build
	$(CXX) $(CXXFLAGS) -Iinclude -pthread $(filter %.cpp,$^) -o $@
build/attendance: src/attendance.cpp src/kv_store.cpp include/*.h src/*.h
	mkdir -p build
	$(CXX) $(CXXFLAGS) -Iinclude -pthread $(filter %.cpp,$^) -o $@
build/tests: tests/test.cpp src/kv_store.cpp include/*.h src/*.h
	mkdir -p build
	$(CXX) $(CXXFLAGS) -DKVSTORE_TEST_FAILPOINTS -Iinclude -pthread $(filter %.cpp,$^) -o $@
test: build/tests
	./build/tests
