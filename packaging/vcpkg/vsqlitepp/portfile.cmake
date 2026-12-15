vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO vinzenz/vsqlite--
    REF "v${VERSION}"
    SHA512 2f4f37d19736d251958361b2aeab8db65183c16e25299a376cf84489a08dcf00be5e90f490093d7bd5ef05e1961929a680fedf938db49ad17182a94d44c0a788
    HEAD_REF master
)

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
