@echo off
rem Configures, builds and tests resin_slicer with MSVC (VS 2022 Build Tools) and, if present, Qt 6.8.3.
setlocal
rem A UTF-8 console: with a localized Visual Studio, cl writes its "including file" lines in the console code page,
rem and in any other than UTF-8 Ninja does not recognise them and records no header dependencies (a changed header
rem then leaves stale objects behind)
chcp 65001 >nul
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if exist C:\Qt\6.8.3\msvc2022_64 set CMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64
rem OpenCASCADE for STEP import, optional (core/CMakeLists.txt)
if exist C:\Tools\occt-8.0.2\cmake set "CMAKE_PREFIX_PATH=%CMAKE_PREFIX_PATH%;C:\Tools\occt-8.0.2"
cmake -S "%~dp0." -B "%~dp0build" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=cl %* || exit /b 1
cmake --build "%~dp0build" || exit /b 1
ctest --test-dir "%~dp0build" --output-on-failure
