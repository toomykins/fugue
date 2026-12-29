fugue_module(fugue_audio)
if(APPLE)
  find_library(AUDIOTOOLBOX_FRAMEWORK AudioToolbox REQUIRED)
  target_link_libraries(fugue_audio PUBLIC ${AUDIOTOOLBOX_FRAMEWORK})
elseif(WIN32)
  target_link_libraries(fugue_audio PUBLIC winmm)
elseif(ANDROID)
  # AAudio output (androidsink.cpp); log is NDK's liblog, kept explicit.
  target_link_libraries(fugue_audio PUBLIC aaudio log)
endif()
# Tracker modules (MOD/S3M/XM/IT, audio/module.cpp) play through libopenmpt, found with pkg-config ("libopenmpt").
#   AUTO (default): used when found; otherwise modules are refused with a warning.
#   ON: required (the Flatpak build sets it), so modules cannot be missing silently.
#   OFF: never used.
set(FUGUE_OPENMPT AUTO CACHE STRING "tracker-module playback via libopenmpt: AUTO, ON or OFF")
set_property(CACHE FUGUE_OPENMPT PROPERTY STRINGS AUTO ON OFF)
string(TOUPPER "${FUGUE_OPENMPT}" _fugue_openmpt)
if(ANDROID AND NOT _fugue_openmpt STREQUAL "OFF" AND VCPKG_MANIFEST_MODE)
  # vcpkg manifest mode installs what vcpkg.json says: the STOCK libopenmpt port, which depends on mpg123 (LGPL-2.1). That
  # must not be linked statically into the app, so on Android manifest mode needs Fugue's overlay port and triplet.
  file(TO_CMAKE_PATH "${VCPKG_OVERLAY_PORTS}" _fugue_overlay_ports)
  if(NOT _fugue_overlay_ports MATCHES "packaging/android/vcpkg/ports")
    message(FATAL_ERROR "fugue-android: vcpkg manifest mode would build the stock libopenmpt port, which depends on mpg123 "
            "(LGPL-2.1) and must not be linked into the app. Pass -DVCPKG_OVERLAY_PORTS=<source>/packaging/android/vcpkg/ports "
            "-DVCPKG_OVERLAY_TRIPLETS=<source>/packaging/android/vcpkg/triplets -DVCPKG_TARGET_TRIPLET=arm64-android-rel, or build "
            "libopenmpt from the overlay yourself and pass -DFUGUE_OPENMPT=ON -DOPENMPT_INCLUDE_DIR/-DOPENMPT_LIBRARY, or "
            "-DFUGUE_OPENMPT=OFF for an Android build without tracker support. See docs/BUILDING.md (Android, tracker music).")
  endif()
endif()
if(NOT _fugue_openmpt STREQUAL "OFF")
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(OPENMPT QUIET IMPORTED_TARGET libopenmpt)
  endif()
  if(NOT OPENMPT_FOUND)
    find_path(OPENMPT_INCLUDE_DIR libopenmpt/libopenmpt.h)
    find_library(OPENMPT_LIBRARY NAMES openmpt libopenmpt)
    if(OPENMPT_INCLUDE_DIR AND OPENMPT_LIBRARY)
      add_library(fugue_openmpt UNKNOWN IMPORTED)
      # FUGUE_OPENMPT_LINK_LIBS: what a static libopenmpt needs besides itself (the Android build passes the C++ runtime's and
      # zlib's link names; a shared libopenmpt and the pkg-config path carry theirs).
      set(FUGUE_OPENMPT_LINK_LIBS "" CACHE STRING "libraries a static libopenmpt needs at link time")
      set_target_properties(fugue_openmpt PROPERTIES IMPORTED_LOCATION "${OPENMPT_LIBRARY}"
                            INTERFACE_INCLUDE_DIRECTORIES "${OPENMPT_INCLUDE_DIR}"
                            INTERFACE_LINK_LIBRARIES "${FUGUE_OPENMPT_LINK_LIBS}")
      set(OPENMPT_FOUND TRUE)
    endif()
  endif()
  if(OPENMPT_FOUND AND ANDROID)
    # The libopenmpt linked into the app must be Fugue's overlay build: no mpg123 (LGPL-2.1). The overlay installs
    # share/libopenmpt/fugue-overlay.txt, and its libopenmpt.pc does not name mpg123/vorbis/ogg; a stock-port library has the
    # reverse. Either test failing stops the configure (a library from the wrong build would otherwise link silently).
    if(OPENMPT_LIBRARY)
      get_filename_component(_fugue_ompt_libdir "${OPENMPT_LIBRARY}" DIRECTORY)
    else()
      set(_fugue_ompt_libdir "${OPENMPT_LIBDIR}")
    endif()
    set(_fugue_ompt_marker "${_fugue_ompt_libdir}/../share/libopenmpt/fugue-overlay.txt")
    set(_fugue_ompt_pc "${_fugue_ompt_libdir}/pkgconfig/libopenmpt.pc")
    set(_fugue_ompt_bad "")
    if(NOT EXISTS "${_fugue_ompt_marker}")
      string(APPEND _fugue_ompt_bad "\n  - ${_fugue_ompt_marker} is missing: this is not Fugue's overlay build")
    endif()
    if(EXISTS "${_fugue_ompt_pc}")
      file(READ "${_fugue_ompt_pc}" _fugue_ompt_pc_text)
      if(_fugue_ompt_pc_text MATCHES "mpg123")
        string(APPEND _fugue_ompt_bad "\n  - ${_fugue_ompt_pc} requires mpg123 (LGPL-2.1)")
      endif()
    endif()
    if(_fugue_ompt_bad)
      message(FATAL_ERROR "fugue-android: the libopenmpt found (${OPENMPT_LIBRARY}${OPENMPT_LIBDIR}) cannot be linked into the app:"
              "${_fugue_ompt_bad}\nBuild it from packaging/android/vcpkg (vcpkg install libopenmpt:arm64-android-rel "
              "--overlay-ports=... --overlay-triplets=... --x-install-root=...), or pass -DFUGUE_OPENMPT=OFF for a build without "
              "tracker support. See docs/BUILDING.md (Android, tracker music).")
    endif()
  endif()
  if(OPENMPT_FOUND)
    message(STATUS "fugue-qt: libopenmpt ${OPENMPT_VERSION} - tracker modules play")
    if(TARGET PkgConfig::OPENMPT)
      target_link_libraries(fugue_audio PUBLIC PkgConfig::OPENMPT)
    else()
      target_link_libraries(fugue_audio PUBLIC fugue_openmpt)
    endif()
    target_compile_definitions(fugue_audio PRIVATE FUGUE_HAVE_OPENMPT=1)
  elseif(ANDROID AND _fugue_openmpt STREQUAL "AUTO")
    message(WARNING "fugue-android: Android build without tracker support: libopenmpt was not found, so MOD/S3M/XM/IT music (vg's lobby "
                    "tracks) will be refused. Build Fugue's overlay libopenmpt and pass -DFUGUE_OPENMPT=ON -DOPENMPT_INCLUDE_DIR=... "
                    "-DOPENMPT_LIBRARY=... -DFUGUE_OPENMPT_LINK_LIBS=z (docs/BUILDING.md, Android, tracker music).")
  elseif(_fugue_openmpt STREQUAL "AUTO")
    message(WARNING "fugue-qt: libopenmpt not found (pkg-config libopenmpt) - tracker modules (MOD/S3M/XM/IT) will be "
                    "refused. Install libopenmpt-dev or point CMAKE_PREFIX_PATH at a libopenmpt prefix to play them.")
  else()
    message(FATAL_ERROR "fugue-qt: FUGUE_OPENMPT=${FUGUE_OPENMPT} but libopenmpt was not found (pkg-config libopenmpt)")
  endif()
elseif(ANDROID)
  message(STATUS "fugue-android: Android build without tracker support (FUGUE_OPENMPT=OFF): MOD/S3M/XM/IT music will be refused")
endif()

# MP3 (audio/mp3.cpp): decoded with the vendored dr_mp3 (public domain / MIT-0). ON on every platform; OFF refuses MP3 as
# unsupported, as before.
option(FUGUE_MP3 "MP3 playback through dr_mp3" ON)
if(FUGUE_MP3)
  target_compile_definitions(fugue_audio PRIVATE FUGUE_HAVE_MP3=1)
endif()
