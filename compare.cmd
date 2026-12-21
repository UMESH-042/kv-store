@echo off
setlocal
cd /d "%~dp0"
if not defined UCRT64_BIN set "UCRT64_BIN=C:\msys64\ucrt64\bin"
if not exist "%UCRT64_BIN%\g++.exe" (
    echo Set UCRT64_BIN to the bin folder of your MSYS2 UCRT64 installation.
    exit /b 1
)
if not exist "%UCRT64_BIN%\libleveldb.dll" (
    echo Install mingw-w64-ucrt-x86_64-leveldb using pacman. See docs\leveldb-comparison.md.
    exit /b 1
)
set "PATH=%UCRT64_BIN%;%PATH%"
if not exist build mkdir build
"%UCRT64_BIN%\g++.exe" -std=c++17 -O2 -DNDEBUG -Wall -Wextra -pthread -Iinclude tools\compare.cpp src\kv_store.cpp -lleveldb -o build\compare.exe || exit /b 1
build\compare.exe %*
exit /b %errorlevel%
