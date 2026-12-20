@echo off
setlocal
cd /d "%~dp0"
if not exist build mkdir build
where cl.exe >nul 2>&1 && goto msvc
set "finder=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%finder%" goto gcc
for /f "usebackq delims=" %%i in (`"%finder%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vsroot=%%i"
if not defined vsroot goto gcc
call "%vsroot%\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 || exit /b 1
:msvc
cl /nologo /EHsc /std:c++17 /W4 /Zi /Iinclude /Fobuild\ /Fdbuild\kv.pdb src\kv_store.cpp src\main.cpp /Febuild\kv.exe || exit /b 1
cl /nologo /EHsc /std:c++17 /W4 /Zi /DKVSTORE_TEST_FAILPOINTS /Iinclude /Fobuild\ /Fdbuild\tests.pdb src\kv_store.cpp tests\test.cpp /Febuild\tests.exe || exit /b 1
cl /nologo /EHsc /std:c++17 /W4 /O2 /Iinclude /Fobuild\ /Fdbuild\bench.pdb src\kv_store.cpp src\benchmark.cpp /Febuild\bench.exe || exit /b 1
cl /nologo /EHsc /std:c++17 /W4 /O2 /Iinclude /Fobuild\ /Fdbuild\attendance.pdb src\kv_store.cpp src\attendance.cpp /Febuild\attendance.exe || exit /b 1
goto test
:gcc
where g++.exe >nul 2>&1 || goto missing
g++ -std=c++17 -Wall -Wextra -g -Iinclude -pthread src\kv_store.cpp src\main.cpp -o build\kv.exe || exit /b 1
g++ -std=c++17 -Wall -Wextra -g -DKVSTORE_TEST_FAILPOINTS -Iinclude -pthread src\kv_store.cpp tests\test.cpp -o build\tests.exe || exit /b 1
g++ -std=c++17 -Wall -Wextra -O2 -Iinclude -pthread src\kv_store.cpp src\benchmark.cpp -o build\bench.exe || exit /b 1
g++ -std=c++17 -Wall -Wextra -O2 -Iinclude -pthread src\kv_store.cpp src\attendance.cpp -o build\attendance.exe || exit /b 1
:test
build\tests.exe
exit /b %errorlevel%
:missing
echo Install Visual Studio Build Tools with Desktop development with C++ and Windows SDK, then retry.
exit /b 1
