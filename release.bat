@echo off
rem Builds and tests HDir, then packs build\HDir-<version>-x64.zip for distribution.
cd /d "%~dp0"
call "%~dp0build.bat" || exit /b 1
ctest --test-dir build --output-on-failure || exit /b 1
cpack --config build\CPackConfig.cmake -B build || exit /b 1
