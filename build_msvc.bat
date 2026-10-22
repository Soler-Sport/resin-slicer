@echo off
rem Configures, builds and tests resin_slicer with MSVC (VS 2022 Build Tools) and, if present, Qt 6.8.3.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if exist C:\Qt\6.8.3\msvc2022_64 set CMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl %* || exit /b 1
cmake --build "%~dp0build" || exit /b 1
ctest --test-dir "%~dp0build" --output-on-failure
