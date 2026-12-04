vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO NVIDIA-RTX/NVRHI
    REF 648f745142a929a1a61c91799a3be1f6969bbcf8
    SHA512 ecbd9a97669405c28db3f1f86b21c3d752bc5a342f9765b948ddd47795720b858e2296e31f00d56c977cf9af9aeb11a563c3e8a7e6ebd433f43bf482aadef285
    HEAD_REF main
    PATCHES
        fix-vcpkg-deps.patch
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DNVRHI_INSTALL=ON
        -DNVRHI_INSTALL_EXPORTS=ON
        -DNVRHI_WITH_NVAPI=OFF
        -DNVRHI_WITH_AFTERMATH=OFF
        -DNVRHI_WITH_RTXMU=OFF
        -DNVRHI_FETCH_VULKAN_HEADERS=OFF
        -DNVRHI_FETCH_DIRECTX_HEADERS=OFF
        -DNVRHI_BUILD_SHARED=ON
    MAYBE_UNUSED_VARIABLES
        NVRHI_FETCH_DIRECTX_HEADERS
)

vcpkg_cmake_install()
vcpkg_cmake_config_fixup(CONFIG_PATH "lib/cmake/nvrhi")
vcpkg_copy_pdbs()

file(REMOVE_RECURSE
    "${CURRENT_PACKAGES_DIR}/debug/include"
    "${CURRENT_PACKAGES_DIR}/debug/share"
)

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE.txt")
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
