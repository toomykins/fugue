# opendream/: joining OpenDream servers. robust/ speaks to the server and reads the libraries it sends, server/ is the
# BYOND server the game window joins, with Within's wire layer. Neither needs Qt or any other part of Fugue.
#
# From Fugue's CMakeLists.txt: fugue_opendream_mode, the `fugue-qt opendream` mode, and FUGUE_HAVE_OPENDREAM in the
# caller, which is off where something needed is missing (FUGUE_OPENDREAM: AUTO, ON or OFF).
# By itself: the same as a program of its own, fugue_opendream, with the programs of tests/, and
#   fugue_engine_table   makes engines/<version>.bin from the libraries of an engine version
cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  project(fugue_opendream LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE RelWithDebInfo)
  endif()
  set(_od_alone ON)
  set(_od_want ON)
else()
  set(_od_alone OFF)
  set(FUGUE_OPENDREAM AUTO CACHE STRING "joining OpenDream servers: AUTO, ON or OFF")
  set_property(CACHE FUGUE_OPENDREAM PROPERTY STRINGS AUTO ON OFF)
  string(TOUPPER "${FUGUE_OPENDREAM}" _od_want)
  set(FUGUE_HAVE_OPENDREAM OFF PARENT_SCOPE)
  if(_od_want STREQUAL "OFF")
    message(STATUS "fugue-qt: OpenDream servers - off (FUGUE_OPENDREAM=OFF), and none of their tests")
    return()
  endif()
endif()

# Within is a BYOND server of its own, https://github.com/toomykins/within, under the same licence as Fugue. The files of it
# that server/ needs are copied to within/ here; without them the whole of it is looked for beside Fugue's folder.
get_filename_component(_od_beside ${CMAKE_CURRENT_SOURCE_DIR}/../../within ABSOLUTE)
set(_od_within ${CMAKE_CURRENT_SOURCE_DIR}/within)
if(NOT EXISTS ${_od_within}/net/server.cpp)
  set(_od_within ${_od_beside})
elseif("${FUGUE_WITHIN_DIR}" STREQUAL "${_od_beside}" AND NOT EXISTS ${_od_beside}/net/server.cpp)
  unset(FUGUE_WITHIN_DIR CACHE)   # a build directory from before the copy was here
endif()
set(FUGUE_WITHIN_DIR ${_od_within} CACHE PATH "folder with Within's net/, proto/, game/ and vm/")

set(_od_why "")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")   # epoll, and ELF directives for the engine tables
  find_package(ZLIB QUIET)
  find_package(OpenSSL QUIET)
  find_package(Threads QUIET)
  find_path(ZSTD_INCLUDE zstd.h)
  find_library(ZSTD_LIBRARY zstd)
  find_path(SODIUM_INCLUDE sodium.h)
  find_library(SODIUM_LIBRARY NAMES libsodium.a sodium)
  mark_as_advanced(ZSTD_INCLUDE ZSTD_LIBRARY SODIUM_INCLUDE SODIUM_LIBRARY)
  set(_od_missing "")
  if(NOT ZLIB_FOUND)
    list(APPEND _od_missing "zlib")
  endif()
  if(NOT ZSTD_INCLUDE OR NOT ZSTD_LIBRARY)
    list(APPEND _od_missing "zstd")
  endif()
  if(NOT OPENSSL_FOUND)
    list(APPEND _od_missing "OpenSSL")
  endif()
  if(NOT SODIUM_INCLUDE OR NOT SODIUM_LIBRARY)
    list(APPEND _od_missing "libsodium (tools/sdk.sh configure provides it)")
  endif()
  if(NOT Threads_FOUND)
    list(APPEND _od_missing "threads")
  endif()
  if(NOT EXISTS ${FUGUE_WITHIN_DIR}/net/server.cpp)
    list(APPEND _od_missing "Within's sources (FUGUE_WITHIN_DIR)")
  endif()
  if(_od_missing)
    string(REPLACE ";" ", " _od_missing "${_od_missing}")
    set(_od_why "not found: ${_od_missing}")
  endif()
else()
  set(_od_why "this part runs on Linux only so far")
endif()
if(_od_why AND _od_want STREQUAL "ON")
  message(FATAL_ERROR "fugue-qt: joining OpenDream servers was asked for, but cannot be built - ${_od_why}")
elseif(_od_why)
  message(STATUS "fugue-qt: OpenDream servers - off, and none of their tests: ${_od_why}")
  return()
endif()
message(STATUS "fugue-qt: OpenDream servers - on")

set(CMAKE_POSITION_INDEPENDENT_CODE ON)
set(CMAKE_AUTOMOC OFF)
# Fugue has headers of the same names as Within (net/frame.h, proto/messages.h), so its folder is not searched here.
set_property(DIRECTORY PROPERTY INCLUDE_DIRECTORIES "")
set(_od_warnings -Wall -Wextra -Wno-missing-field-initializers)

# The tables in engines/, one for each engine version, become part of the program.
file(GLOB engines CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/engines/*.bin)
set(blobs "")
set(list "")
set(n 0)
foreach(file ${engines})
  get_filename_component(version ${file} NAME)
  string(REGEX REPLACE "\\.bin$" "" version ${version})
  string(APPEND blobs "asm(\".section .rodata\\n.balign 16\\nengine${n}:\\n.incbin \\\"${file}\\\"\\nengine${n}end:\\n.byte 0\\n.previous\\n\");\n"
    "extern const char engine${n}[] asm(\"engine${n}\"), engine${n}end[] asm(\"engine${n}end\");\n")
  string(APPEND list "    {\"${version}\", engine${n}, engine${n}end},\n")
  math(EXPR n "${n} + 1")
endforeach()
file(CONFIGURE OUTPUT enginelist.cpp @ONLY CONTENT "namespace robust {
struct Engine {
    const char* version;
    const char *begin, *end;
};
@blobs@extern const Engine kEngines[];
const Engine kEngines[] = {
@list@    {nullptr, nullptr, nullptr},
};
}  // namespace robust
")
set_property(SOURCE ${CMAKE_CURRENT_BINARY_DIR}/enginelist.cpp APPEND PROPERTY OBJECT_DEPENDS "${engines}")

# The part that reads a server's libraries, without the BYOND side: the tests' programs need no more.
add_library(fugue_robust STATIC robust/account.cpp robust/https.cpp robust/json.cpp robust/server.cpp robust/engines.cpp
  robust/clr.cpp robust/schema.cpp robust/lidgren.cpp robust/session.cpp robust/looks.cpp
  ${CMAKE_CURRENT_BINARY_DIR}/enginelist.cpp)
target_include_directories(fugue_robust PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/robust ${ZSTD_INCLUDE} ${SODIUM_INCLUDE}
  ${ZLIB_INCLUDE_DIRS} ${OPENSSL_INCLUDE_DIR})
# By file: the imported targets do not exist in the directory of the program that links this.
set(_od_threads ${CMAKE_THREAD_LIBS_INIT})
target_link_libraries(fugue_robust PUBLIC ${ZLIB_LIBRARIES} ${ZSTD_LIBRARY} ${SODIUM_LIBRARY} ${OPENSSL_LIBRARIES} ${_od_threads})
target_compile_options(fugue_robust PRIVATE ${_od_warnings})

# What server/ needs of Within, and server/ itself.
set(_od_server server/byond_server.cpp)
set(_od_within_sources net/cipher net/frame net/resid net/datagram net/link net/login net/server net/hublink
  net/transport_epoll net/platform_posix proto/messages proto/resource_msgs proto/world_msgs game/wire game/clienttext vm/hash)
foreach(f ${_od_within_sources})
  list(APPEND _od_server ${FUGUE_WITHIN_DIR}/${f}.cpp)
endforeach()
function(fugue_byond_server name kind)
  add_library(${name} ${kind} ${_od_server})
  target_include_directories(${name} PRIVATE ${FUGUE_WITHIN_DIR} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/server)
  target_link_libraries(${name} PRIVATE ${_od_threads})
  target_compile_options(${name} PRIVATE ${_od_warnings})
endfunction()
fugue_byond_server(fugue_byond_server STATIC)

add_library(fugue_opendream_mode STATIC opendream.cpp robust/player.cpp robust/shows.cpp robust/windows.cpp robust/world.cpp)
target_link_libraries(fugue_opendream_mode PRIVATE fugue_robust fugue_byond_server)
target_compile_options(fugue_opendream_mode PRIVATE ${_od_warnings})

if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
  add_subdirectory(tests)
endif()
if(NOT _od_alone)
  set(FUGUE_HAVE_OPENDREAM ON PARENT_SCOPE)
  return()
endif()

add_executable(fugue_opendream main.cpp)
target_link_libraries(fugue_opendream PRIVATE fugue_opendream_mode)
add_executable(fugue_engine_table robust/enginetable.cpp)
target_link_libraries(fugue_engine_table PRIVATE fugue_robust)
