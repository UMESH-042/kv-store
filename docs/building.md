# Build and embed KV-Store with CMake

[User guide](user-guide.md) · [Workload experiments](workloads.md) · [Manual workflows](maintainers.md)

The regular `build.cmd` and Makefile still work. CMake adds an optional way to link the engine from another project. Use CMake 3.16 or newer and a C++17 compiler with filesystem and threading support. Version 3.20 or newer is convenient for the commands below.

## Windows PowerShell

Install the CMake tools component of Visual Studio Build Tools with the C++ desktop workload, or install CMake separately and make sure `cmake --version` works in a new terminal. From the project root, use a Visual Studio x64 generator.

```powershell
cmake -S . -B build\cmake -A x64
cmake --build build\cmake --config Release --parallel 2
ctest --test-dir build\cmake -C Release --output-on-failure
.\build\cmake\Release\attendance-demo.exe ("build\example-" + (Get-Date -Format 'yyyyMMdd-HHmmss'))
```

Expect the engine and workload smoke tests to pass. The example prints one live attendance record after replay and checks that compaction preserves it. For a MinGW build use a different build directory, `-G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release` instead of `-A x64` and omit the `Release\` subdirectory when running the executable. Use a matching MinGW LevelDB library for the optional comparison.

## Linux

```bash
cmake -S . -B build/cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build/cmake --parallel 2
ctest --test-dir build/cmake --output-on-failure
./build/cmake/attendance-demo "build/example-$(date +%s)"
```

If your CTest lacks `--test-dir`, change into the build folder and run `ctest -C Release --output-on-failure` there.

## Use the library in another application

Place a checkout of this repository under `vendor/kv-store` in the application's source tree. Use this minimal parent `CMakeLists.txt` next to your `main.cpp`.

```cmake
cmake_minimum_required(VERSION 3.16)
project(my_app LANGUAGES CXX)
add_subdirectory(vendor/kv-store)
add_executable(my_app main.cpp)
target_link_libraries(my_app PRIVATE KVStore::kvstore)
```

Use the [short C++ example](../README.md#use-it-in-c) as `main.cpp`. The library target propagates include paths, C++17 and threads. A parent build gets just the static library. Command-line tools and test-only crash injection stay separate.

A top-level build produces `kv`, `bench`, `attendance`, `attendance-demo` and `workloads`. The test executable is enabled unless `BUILD_TESTING=OFF`. Only `KVSTORE_WITH_LEVELDB=ON` adds the optional `workloads-leveldb` target.
