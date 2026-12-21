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

# Optional. The regular build and test suite do not depend on LevelDB.
LEVELDB_LIBS ?= -lleveldb
build/compare: tools/compare.cpp tools/reference_store.h src/kv_store.cpp include/*.h src/*.h
	mkdir -p build
	$(CXX) $(CXXFLAGS) -DNDEBUG -Iinclude $(LEVELDB_CPPFLAGS) -pthread $(filter %.cpp,$^) $(LEVELDB_LIBS) -o $@

build/compare-rocks: tools/compare.cpp tools/reference_store.h src/kv_store.cpp include/*.h src/*.h
	mkdir -p build
	$(CXX) $(CXXFLAGS) -DNDEBUG -DKV_ROCKSDB -Iinclude -pthread $(filter %.cpp,$^) -lrocksdb -o $@
