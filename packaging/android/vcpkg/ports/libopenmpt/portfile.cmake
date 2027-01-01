vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO OpenMPT/openmpt
    REF "libopenmpt-${VERSION}"
    SHA512 f9a0398f607349c55abf91bc22ea52c4e200c8c9e95c11d0ac0eb8c7f5b46c4885b65acc3d7e639c9d828fd0d9d84b5a51f8a010a995f8ef593d93c33a9b3b10
    HEAD_REF master
)

file(COPY "${CMAKE_CURRENT_LIST_DIR}/CMakeLists.txt" DESTINATION "${SOURCE_PATH}")

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        "-DVERSION=${VERSION}"
)
vcpkg_cmake_install()
vcpkg_cmake_config_fixup()
vcpkg_fixup_pkgconfig()
vcpkg_copy_pdbs()

if(VCPKG_LIBRARY_LINKAGE STREQUAL "static")
    vcpkg_replace_string(${CURRENT_PACKAGES_DIR}/include/libopenmpt/libopenmpt_config.h "defined(LIBOPENMPT_USE_DLL)" "0")
else()
    vcpkg_replace_string(${CURRENT_PACKAGES_DIR}/include/libopenmpt/libopenmpt_config.h "defined(LIBOPENMPT_USE_DLL)" "1")
endif()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")

# Marker for Fugue's Android configure (audio/CMakeLists.txt): this libopenmpt is the overlay build (no mpg123, no LGPL code).
file(WRITE "${CURRENT_PACKAGES_DIR}/share/libopenmpt/fugue-overlay.txt"
  "libopenmpt built by Fugue's overlay port (packaging/android/vcpkg): no mpg123, no libogg/libvorbis; minimp3 and stb_vorbis bundled.\n")

# The bundled decoders' notices travel with the library's copyright file.
file(READ "${SOURCE_PATH}/include/minimp3/LICENSE" _minimp3_license)
file(APPEND "${CURRENT_PACKAGES_DIR}/share/libopenmpt/copyright" "\n\n--- minimp3 (bundled, CC0 1.0) ---\n${_minimp3_license}")
