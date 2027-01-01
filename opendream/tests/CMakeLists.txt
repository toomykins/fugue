# In Fugue's build: the suites of opendream/, which need no server and no network but the loopback.
#   opendream_selftest   a player of Fugue (play.h) on server/, in one program
#   opendream_robust     robust/ and the options of `fugue-qt opendream`, with library/ as a server's library
#   opendream_fuzz       robust/ reads damaged libraries, always the same ones
# With opendream/ by itself: the programs that odtest.sh and probe.sh run against an OpenDream server.
#   robust_probe         robust/ joins a server and prints what it is told
#   robust_fuzz          opendream_fuzz for as long as wanted
#   odtest               a player of Fugue plays in world/od.dm
if(NOT _od_alone)
  set(fugue_player fugue_net fugue_model fugue_proto fugue_canon)
  fugue_test_suite(opendream_selftest_test selftest.cpp)
  target_sources(opendream_selftest_test PRIVATE play.cpp)
  target_link_libraries(opendream_selftest_test PRIVATE ${fugue_player} fugue_render fugue_robust fugue_byond_server)
  target_compile_options(opendream_selftest_test PRIVATE ${_od_warnings})
  fugue_add_test(opendream_selftest fugue_tests opendream_selftest)

  fugue_test_suite(opendream_fuzz_test fuzz.cpp)
  target_link_libraries(opendream_fuzz_test PRIVATE fugue_robust)
  target_compile_options(opendream_fuzz_test PRIVATE ${_od_warnings})
  target_compile_definitions(opendream_fuzz_test PRIVATE FUGUE_OD_LIBRARY="${CMAKE_CURRENT_SOURCE_DIR}/library")
  fugue_add_test(opendream_fuzz fugue_tests opendream_fuzz)

  set(CMAKE_AUTOMOC ON)
  fugue_test_suite(opendream_robust_test robust_test.cpp)
  target_include_directories(opendream_robust_test PRIVATE ${PROJECT_SOURCE_DIR})
  target_link_libraries(opendream_robust_test PRIVATE fugue_opendream_mode fugue_robust Qt6::Core Qt6::Test)
  target_compile_options(opendream_robust_test PRIVATE ${_od_warnings})
  target_compile_definitions(opendream_robust_test PRIVATE FUGUE_OD_LIBRARY="${CMAKE_CURRENT_SOURCE_DIR}/library")
  fugue_add_test(opendream_robust fugue_tests opendream_robust -o -,txt)
  return()
endif()

add_executable(robust_probe probe.cpp)
target_link_libraries(robust_probe PRIVATE fugue_robust)
add_executable(robust_fuzz EXCLUDE_FROM_ALL fuzz.cpp)
target_link_libraries(robust_fuzz PRIVATE fugue_robust)

# Fugue's parts are compiled in, not put in an archive: the decoders of proto/ register themselves from static objects.
get_filename_component(_od_fugue ${CMAKE_CURRENT_SOURCE_DIR}/../.. ABSOLUTE)
file(GLOB _od_player CONFIGURE_DEPENDS ${_od_fugue}/net/*.cpp ${_od_fugue}/model/*.cpp ${_od_fugue}/proto/*.cpp
  ${_od_fugue}/tools/canon_json/*.cpp)
add_executable(odtest EXCLUDE_FROM_ALL odtest.cpp play.cpp ${_od_player})
target_include_directories(odtest PRIVATE ${_od_fugue})
target_link_libraries(odtest PRIVATE ${_od_threads})
target_compile_options(odtest PRIVATE ${_od_warnings})
