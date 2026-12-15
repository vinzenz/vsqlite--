# This overlay port builds the vsqlite++ source tree it is part of, so the port in a release
# tag or source archive installs exactly that release. A port that downloads the release
# tarball instead has to pin the tarball's hash, which a tagged tree cannot contain: every
# tag would carry a port for the previous release.
get_filename_component(SOURCE_PATH "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT EXISTS "${SOURCE_PATH}/VERSION" OR NOT EXISTS "${SOURCE_PATH}/include/sqlite/connection.hpp")
    message(FATAL_ERROR
        "The vsqlitepp overlay port builds the vsqlite++ source tree it is part of. "
        "Use it from a checkout or source archive: --overlay-ports=<vsqlite++>/packaging/vcpkg")
endif()
file(READ "${SOURCE_PATH}/VERSION" source_version)
string(STRIP "${source_version}" source_version)
if(NOT source_version STREQUAL VERSION)
    message(FATAL_ERROR
        "packaging/vcpkg/vsqlitepp/vcpkg.json declares version ${VERSION}, "
        "but the source tree is version ${source_version}. Update vcpkg.json.")
endif()

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DVSQLITE_BUILD_EXAMPLES=OFF
        -DVSQLITE_BUILD_TESTS=OFF
        -DVSQLITE_BUNDLED_SQLITE=OFF
)

vcpkg_cmake_install()
vcpkg_cmake_config_fixup(PACKAGE_NAME vsqlitepp CONFIG_PATH lib/cmake/vsqlitepp)
vcpkg_fixup_pkgconfig()

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")

file(REMOVE_RECURSE
    "${CURRENT_PACKAGES_DIR}/debug/include"
    "${CURRENT_PACKAGES_DIR}/debug/share"
)

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/COPYING")
