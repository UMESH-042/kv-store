@echo off
setlocal
cd /d "%~dp0"
if not exist build mkdir build
if /I "%~1"=="gcc" goto gcc
where cl.exe >nul 2>&1 && goto msvc
set "finder=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%finder%" goto gcc
for /f "usebackq delims=" %%i in (`"%finder%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vsroot=%%i"
if not defined vsroot goto gcc
call "%vsroot%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 || exit /b 1
:msvc
rem Separate compiler and linker debug files and skip incremental linking.
cl /nologo /EHsc /std:c++17 /W4 /Zi /Iinclude /Fobuild\ /Fdbuild\kv-compiler.pdb src\kv_store.cpp src\main.cpp /Febuild\kv.exe /link /DEBUG:FULL /INCREMENTAL:NO || exit /b 1
cl /nologo /EHsc /std:c++17 /W4 /Zi /DKVSTORE_TEST_FAILPOINTS /Iinclude /Fobuild\ /Fdbuild\tests-compiler.pdb src\kv_store.cpp tests\test.cpp /Febuild\tests.exe /link /DEBUG:FULL /INCREMENTAL:NO || exit /b 1
cl /nologo /EHsc /std:c++17 /W4 /O2 /Iinclude /Fobuild\ /Fdbuild\bench.pdb src\kv_store.cpp src\benchmark.cpp /Febuild\bench.exe || exit /b 1
cl /nologo /EHsc /std:c++17 /W4 /O2 /Iinclude /Fobuild\ /Fdbuild\attendance.pdb src\kv_store.cpp src\attendance.cpp /Febuild\attendance.exe || exit /b 1
goto test
:gcc
where g++.exe >nul 2>&1 || goto missing
echo Building with g++
g++ -std=c++17 -Wall -Wextra -g -Iinclude -pthread src\kv_store.cpp src\main.cpp -o build\kv.exe || exit /b 1
g++ -std=c++17 -Wall -Wextra -g -DKVSTORE_TEST_FAILPOINTS -Iinclude -pthread src\kv_store.cpp tests\test.cpp -o build\tests.exe || exit /b 1
g++ -std=c++17 -Wall -Wextra -O2 -Iinclude -pthread src\kv_store.cpp src\benchmark.cpp -o build\bench.exe || exit /b 1
g++ -std=c++17 -Wall -Wextra -O2 -Iinclude -pthread src\kv_store.cpp src\attendance.cpp -o build\attendance.exe || exit /b 1
:test
build\tests.exe
exit /b %errorlevel%
:missing
echo g++ was not found. Check PATH for MSYS2 UCRT64 or run build.cmd with Visual Studio C++ Build Tools.
exit /b 1
