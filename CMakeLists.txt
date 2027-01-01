cmake_minimum_required(VERSION 3.20)
project(fugue_qt VERSION 0.7.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()
if(MSVC)
  add_compile_options(/W4 /wd4100 /utf-8 /bigobj /Zc:__cplusplus)
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
  # Narrow paths and argv are UTF-8 throughout the client, including the Qt-free modules.
  add_library(fugue_manifest INTERFACE)
  target_sources(fugue_manifest INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}/packaging/windows/fugue.manifest")
  link_libraries(fugue_manifest)
else()
  add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()
if(WIN32)
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
  link_libraries(ws2_32 advapi32)
endif()
add_compile_definitions(FUGUE_VERSION="${PROJECT_VERSION}")   # fugue_version.h

# HTML pane backend: desktop uses Qt WebEngine; Android uses its native android.webkit.WebView through a small Java
# helper (androidwebview, the Android default) or the inert placeholder panes with native headless browser handshakes
# (none, kept as an explicit fallback; shell/browsehost_none.cpp, model/headlessacks.h).
if(ANDROID)
  set(FUGUE_HTML_BACKEND "androidwebview" CACHE STRING "HTML pane backend: webengine, androidwebview or none")
  if(NOT DEFINED QT_ANDROID_DEPLOYMENT_TYPE)
    set(QT_ANDROID_DEPLOYMENT_TYPE "Debug" CACHE STRING "Android package deployment type: Debug (debug-signed APK) or Release")
  endif()
else()
  set(FUGUE_HTML_BACKEND "webengine" CACHE STRING "HTML pane backend: webengine, androidwebview or none")
endif()
set_property(CACHE FUGUE_HTML_BACKEND PROPERTY STRINGS webengine androidwebview none)
if(FUGUE_HTML_BACKEND STREQUAL "webengine")
  add_compile_definitions(FUGUE_HTML_WEBENGINE=1 FUGUE_HTML_WEBVIEW=0)
elseif(FUGUE_HTML_BACKEND STREQUAL "androidwebview")
  if(NOT ANDROID)
    message(FATAL_ERROR "FUGUE_HTML_BACKEND=androidwebview is only available for Android builds")
  endif()
  add_compile_definitions(FUGUE_HTML_WEBENGINE=0 FUGUE_HTML_WEBVIEW=1)
elseif(FUGUE_HTML_BACKEND STREQUAL "none")
  add_compile_definitions(FUGUE_HTML_WEBENGINE=0 FUGUE_HTML_WEBVIEW=0)
else()
  message(FATAL_ERROR "FUGUE_HTML_BACKEND must be webengine, androidwebview or none, got '${FUGUE_HTML_BACKEND}'")
endif()

# The metainfo must list the version being built. Android is not packaged as a Flatpak.
if(NOT ANDROID)
  file(GLOB _metainfo ${CMAKE_CURRENT_SOURCE_DIR}/packaging/flatpak/*.metainfo.xml)
  if(_metainfo)
    file(READ ${_metainfo} _metainfo_text)
    if(NOT _metainfo_text MATCHES "<release version=\"${PROJECT_VERSION}\"")
      message(FATAL_ERROR "packaging/flatpak metainfo has no <release> for ${PROJECT_VERSION}")
    endif()
  endif()
endif()

# Release build: the player-facing binary. The pager is the no-argument default. Test hooks (FUGUE_AUTO_*, pager
# --auto-join/--quit-after) are compiled out, and the client disables core dumps (PR_SET_DUMPABLE=0 on Linux).
option(FUGUE_RELEASE "build the shippable fugue-qt (pager default, no dev hooks)" OFF)

# Headless-only build: just the Qt-free/Core modules, tools and tests (no window, no pager UI). This is an explicit opt-out;
# without it a missing Qt Widgets/WebEngine/WebChannel is a configure ERROR, so nobody ends up with a build that silently
# contains no application.
option(FUGUE_HEADLESS_ONLY "build only the headless modules, tools and tests (no window binary, no pager UI)" OFF)
if(FUGUE_HEADLESS_ONLY)
  set(FUGUE_BUILD_SHELL OFF CACHE BOOL "build shell/ and the fugue-qt window binary" FORCE)
endif()

# Test suites: desktop and headless builds keep building them; the Android app build does not register the QtTest runner.
if(ANDROID)
  set(_fugue_tests_default OFF)
else()
  set(_fugue_tests_default ON)
endif()
option(FUGUE_BUILD_TESTS "build the test suites and the fugue_tests runner" ${_fugue_tests_default})

# Cap build parallelism: compile jobs for QtTest-heavy translation units are large (the heaviest measured about 860 MiB).
# The default is one job per GiB of memory available at configure time, at most one per core. Override per build with
# -DFUGUE_COMPILE_JOBS=N.
cmake_host_system_information(RESULT _fugue_mem_mib QUERY AVAILABLE_PHYSICAL_MEMORY)
cmake_host_system_information(RESULT _fugue_cores QUERY NUMBER_OF_LOGICAL_CORES)
math(EXPR _fugue_jobs "${_fugue_mem_mib} / 1024")
if(_fugue_jobs GREATER _fugue_cores)
  set(_fugue_jobs ${_fugue_cores})
endif()
if(_fugue_jobs LESS 1)
  set(_fugue_jobs 1)
endif()
set(FUGUE_COMPILE_JOBS ${_fugue_jobs} CACHE STRING "max concurrent compile jobs (Ninja job pool)")
set_property(GLOBAL PROPERTY JOB_POOLS fugue_compile=${FUGUE_COMPILE_JOBS} fugue_link=2)
set(CMAKE_JOB_POOL_COMPILE fugue_compile)
set(CMAKE_JOB_POOL_LINK fugue_link)

# Headless modules (net, proto, tools) need at most Qt6::Core; tests need Qt6::Test.
# Widgets and WebEngine are for shell/ only.
find_package(Qt6 REQUIRED COMPONENTS Core)
find_package(Qt6 QUIET OPTIONAL_COMPONENTS Test)   # only the test targets need it
find_package(ZLIB)   # gzip bundles; optional

enable_testing()
include_directories(${CMAKE_CURRENT_SOURCE_DIR})   # includes are "net/cipher.h", "proto/registry.h", ...
include(cmake/FugueModule.cmake)
if(FUGUE_BUILD_TESTS)
  include(cmake/FugueTests.cmake)
endif()

# Module rule: a module directory's CMakeLists.txt calls `fugue_module(<target>)`, which globs <dir>/*.cpp into an
# OBJECT library (some modules add options or tools after it). New .cpp files need no edit to any shared list. A new
# module directory adds one name to the list below; model, skin, audio, account and pager are included when they have a CMakeLists.txt.
add_subdirectory(net)
add_subdirectory(proto)
add_subdirectory(tools)
add_subdirectory(opendream)   # sets FUGUE_HAVE_OPENDREAM; before pager/, which asks
foreach(m model skin render audio account pager)
  if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/${m}/CMakeLists.txt)
    add_subdirectory(${m})
  endif()
endforeach()

# shell/ + app/ are REQUIRED unless you opt out: -DFUGUE_HEADLESS_ONLY=ON (or -DFUGUE_BUILD_SHELL=OFF) builds just the
# headless modules, tools and tests. The default WebEngine backend needs Qt Widgets + WebEngineWidgets + WebChannel;
# androidwebview and none need only Qt Widgets + Network (JNI is part of Core on Android).
option(FUGUE_BUILD_SHELL "build shell/ and the fugue-qt window binary (needs Qt Widgets + WebEngineWidgets + WebChannel on webengine)" ON)
if(FUGUE_BUILD_SHELL)
  find_package(Qt6 QUIET OPTIONAL_COMPONENTS Gui Widgets Network WebEngineWidgets WebChannel)
  # Gamepad input (shell/sdlgamepad.cpp) comes from SDL3 (zlib licence). Without it the client
  # builds and runs as before, with no desktop gamepad support. Make the target visible to shell and tests.
  set(FUGUE_GAMEPAD AUTO CACHE STRING "gamepad input via SDL3: AUTO, ON or OFF")
  set_property(CACHE FUGUE_GAMEPAD PROPERTY STRINGS AUTO ON OFF)
  string(TOUPPER "${FUGUE_GAMEPAD}" _fugue_gamepad)
  if(NOT _fugue_gamepad STREQUAL "OFF")
    find_package(SDL3 CONFIG QUIET)
  endif()
  if(TARGET SDL3::SDL3)
    message(STATUS "fugue-qt: SDL3 ${SDL3_VERSION} - gamepads work")
  elseif(_fugue_gamepad STREQUAL "ON")
    message(FATAL_ERROR "fugue-qt: FUGUE_GAMEPAD=ON but SDL3 was not found (find_package(SDL3 CONFIG))")
  elseif(_fugue_gamepad STREQUAL "AUTO")
    message(STATUS "fugue-qt: SDL3 not found - gamepads are not supported (install SDL3 or point CMAKE_PREFIX_PATH at it)")
  endif()
  if(FUGUE_HTML_BACKEND STREQUAL "webengine")
    if(Qt6Widgets_FOUND AND Qt6WebEngineWidgets_FOUND AND Qt6WebChannel_FOUND)
      add_subdirectory(shell)
      add_subdirectory(app)
    else()
      message(FATAL_ERROR "fugue-qt: Qt6 Widgets, WebEngineWidgets and WebChannel are required to build the application "
                          "(install the Qt6 WebEngine development packages), but were not all found. "
                          "To build only the headless modules, tools and tests, configure with -DFUGUE_HEADLESS_ONLY=ON.")
    endif()
  else()
    if(Qt6Widgets_FOUND AND Qt6Network_FOUND)
      add_subdirectory(shell)
      add_subdirectory(app)
    else()
      message(FATAL_ERROR "fugue-qt: Qt6 Widgets and Network are required to build the application with "
                          "FUGUE_HTML_BACKEND=${FUGUE_HTML_BACKEND}, but were not all found. "
                          "To build only the headless modules, tools and tests, configure with -DFUGUE_HEADLESS_ONLY=ON.")
    endif()
  endif()
endif()
# tests/ is optional: built only when present and enabled.
if(FUGUE_BUILD_TESTS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
  add_subdirectory(tests)
endif()
if(FUGUE_BUILD_TESTS)
  fugue_finish_tests()
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/cmake/devtree.cmake)
  include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/devtree.cmake)
endif()
