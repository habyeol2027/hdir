cmake_minimum_required(VERSION 3.20)
project(HDir VERSION 0.9.8 LANGUAGES C CXX RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_definitions(UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN
                        WINVER=0x0A00 _WIN32_WINNT=0x0A00)
if(MINGW)
  add_compile_options(-Wall -Wextra -finput-charset=UTF-8)
  add_link_options(-static -municode $<$<CONFIG:Release>:-s>)
elseif(MSVC)
  add_compile_options(/utf-8 /W4)
endif()

# Built from source: the libz.a of some toolchains (Strawberry Perl) needs a DLL that other PCs do not have.
add_library(zlib_static STATIC
  third_party/zlib/adler32.c third_party/zlib/crc32.c third_party/zlib/deflate.c third_party/zlib/inffast.c
  third_party/zlib/inflate.c third_party/zlib/inftrees.c third_party/zlib/trees.c third_party/zlib/zutil.c)
target_include_directories(zlib_static PUBLIC third_party/zlib)
target_compile_options(zlib_static PRIVATE -w)

# Engine: no window code here, so it can be tested without the UI.
add_library(hdir_core STATIC
  src/core/dir_listing.cpp src/core/network.cpp src/core/path_util.cpp src/core/places.cpp src/core/settings.cpp
  src/core/file_ops.cpp src/core/recycle.cpp
  src/core/remote.cpp src/core/net.cpp src/core/ftp.cpp src/core/sftp.cpp src/core/remote_ops.cpp
  src/core/filter.cpp src/core/text_file.cpp
  src/core/search.cpp src/core/file_index.cpp src/core/pc_index.cpp src/core/multi_rename.cpp src/core/compare.cpp src/core/archive.cpp src/core/zip.cpp src/core/zip_crypto.cpp src/core/inflate64.cpp
  src/core/git_status.cpp src/core/document.cpp src/core/disk_usage.cpp src/core/highlight.cpp
  src/core/text_diff.cpp src/core/checksum.cpp src/core/text_edit.cpp src/core/toolbar.cpp src/core/icon_art.cpp src/core/terminal.cpp src/core/command_line.cpp src/core/shortcuts.cpp src/core/path_complete.cpp
  src/core/i18n.cpp src/core/lang/ko.cpp
  src/core/lang/de.cpp src/core/lang/es.cpp src/core/lang/fr.cpp src/core/lang/mn.cpp src/core/lang/ru.cpp src/core/lang/ja.cpp src/core/lang/zh-hans.cpp src/core/lang/zh-hant.cpp)
target_link_libraries(hdir_core PUBLIC zlib_static shell32 shlwapi ole32 uuid bcrypt advapi32)
target_include_directories(hdir_core PUBLIC src)

add_executable(hdir WIN32
  src/main.cpp src/ui/app.cpp src/ui/widgets.cpp src/ui/file_list.cpp src/ui/thumbs.cpp
  src/ui/panel.cpp src/ui/main_window.cpp src/ui/dialog.cpp src/ui/jobs.cpp
  src/ui/shell.cpp src/ui/viewer.cpp src/ui/tool_window.cpp src/ui/tool_tabs.cpp src/ui/shortcut_window.cpp src/ui/search_window.cpp src/ui/pc_search_window.cpp
  src/ui/rename_window.cpp src/ui/compare_window.cpp src/ui/usage_window.cpp
  src/ui/diff_window.cpp src/ui/checksum_window.cpp src/ui/servers_window.cpp src/ui/palette.cpp src/ui/path_list.cpp src/ui/quick_menu.cpp src/ui/toolbar.cpp src/ui/scrollbars.cpp src/ui/list_menu.cpp src/ui/pdf.cpp res/hdir.rc)
target_link_libraries(hdir PRIVATE hdir_core
  comctl32 uxtheme dwmapi shell32 shlwapi ole32 gdi32 user32 advapi32 psapi
  msimg32 windowscodecs comdlg32 imm32)

# For "About HDir". A new version also has to go into res/hdir.rc.
set_source_files_properties(src/ui/main_window.cpp PROPERTIES COMPILE_DEFINITIONS "HDIR_VERSION=L\"${PROJECT_VERSION}\"")

add_executable(hdir_tests tests/test_core.cpp)
target_link_libraries(hdir_tests PRIVATE hdir_core)
enable_testing()
add_test(NAME core COMMAND hdir_tests)

add_executable(hdir_test_ops tests/test_ops.cpp)
target_link_libraries(hdir_test_ops PRIVATE hdir_core)
add_test(NAME ops COMMAND hdir_test_ops)

add_executable(hdir_test_text tests/test_text.cpp)
target_link_libraries(hdir_test_text PRIVATE hdir_core)
add_test(NAME text COMMAND hdir_test_text)

add_executable(hdir_test_drop tests/test_drop.cpp src/ui/shell.cpp src/ui/app.cpp)
target_link_libraries(hdir_test_drop PRIVATE hdir_core comctl32 uxtheme dwmapi shell32 shlwapi ole32 gdi32 user32 advapi32 uuid)
add_test(NAME drop COMMAND hdir_test_drop)

add_executable(hdir_test_tools tests/test_tools.cpp)
target_link_libraries(hdir_test_tools PRIVATE hdir_core)
add_test(NAME tools COMMAND hdir_test_tools)

add_executable(hdir_test_archive tests/test_archive.cpp)
target_link_libraries(hdir_test_archive PRIVATE hdir_core)
add_test(NAME archive COMMAND hdir_test_archive)

add_executable(hdir_test_extras tests/test_extras.cpp)
target_link_libraries(hdir_test_extras PRIVATE hdir_core)
add_test(NAME extras COMMAND hdir_test_extras)

add_executable(hdir_test_compare tests/test_compare.cpp)
target_link_libraries(hdir_test_compare PRIVATE hdir_core)
add_test(NAME compare COMMAND hdir_test_compare)

add_executable(hdir_test_thumbs tests/test_thumbs.cpp src/ui/thumbs.cpp)
target_link_libraries(hdir_test_thumbs PRIVATE hdir_core shell32 ole32 gdi32 user32 uuid)
add_test(NAME thumbs COMMAND hdir_test_thumbs)

add_executable(hdir_test_toolbar tests/test_toolbar.cpp)
target_link_libraries(hdir_test_toolbar PRIVATE hdir_core)
add_test(NAME toolbar COMMAND hdir_test_toolbar)

add_executable(hdir_test_index tests/test_index.cpp)
target_link_libraries(hdir_test_index PRIVATE hdir_core)
foreach(part list watched unwatched)  # they do not depend on each other
  add_test(NAME index_${part} COMMAND hdir_test_index ${part})
endforeach()

add_executable(hdir_test_panels tests/test_panels.cpp)
target_link_libraries(hdir_test_panels PRIVATE hdir_core)
add_test(NAME panels COMMAND hdir_test_panels)

# Talks with servers of its own on 127.0.0.1, and with nothing else.
add_executable(hdir_test_remote tests/test_remote.cpp)
target_link_libraries(hdir_test_remote PRIVATE hdir_core ws2_32 secur32 crypt32 ncrypt)
add_test(NAME remote COMMAND hdir_test_remote)

# Reads the key tables of the main window, to find keys that F1 does not show.
add_executable(hdir_test_shortcuts tests/test_shortcuts.cpp)
target_link_libraries(hdir_test_shortcuts PRIVATE hdir_core)
target_compile_definitions(hdir_test_shortcuts PRIVATE HDIR_SRC="${CMAKE_SOURCE_DIR}/src")
add_test(NAME shortcuts COMMAND hdir_test_shortcuts)

# Reads the source as well, to find texts without a translation.
add_executable(hdir_test_i18n tests/test_i18n.cpp)
target_link_libraries(hdir_test_i18n PRIVATE hdir_core)
target_compile_definitions(hdir_test_i18n PRIVATE HDIR_SRC="${CMAKE_SOURCE_DIR}/src")
add_test(NAME i18n COMMAND hdir_test_i18n)

# With only Windows itself in the path, a DLL of the toolchain that slipped in makes the tests fail.
if(WIN32)
  set(test_path "$ENV{SystemRoot}/System32")
  find_program(GIT_CMD git PATHS "$ENV{ProgramFiles}/Git/cmd" NO_DEFAULT_PATH)  # this folder has no DLLs
  if(GIT_CMD)
    string(APPEND test_path "\\;$ENV{ProgramFiles}/Git/cmd")
  endif()
  set_tests_properties(core ops text drop tools archive extras compare thumbs toolbar index_list index_watched index_unwatched panels remote i18n shortcuts PROPERTIES ENVIRONMENT "PATH=${test_path}" TIMEOUT 120)
endif()

# cpack --config build/CPackConfig.cmake: the ZIP to give away. The notices must go along with the program.
install(TARGETS hdir DESTINATION .)
install(FILES LICENSE.txt THIRD-PARTY-NOTICES.txt DESTINATION .)
set(CPACK_GENERATOR ZIP)
set(CPACK_PACKAGE_FILE_NAME "HDir-${PROJECT_VERSION}-x64")
set(CPACK_PACKAGE_DIRECTORY "${CMAKE_BINARY_DIR}")
include(CPack)
