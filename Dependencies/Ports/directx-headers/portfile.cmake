vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO Microsoft/DirectX-Headers
    # nvrhi's D3D12 backend needs the cooperative vector / linear algebra declarations from this preview
    # release; it is the tag nvrhi itself fetches (NVRHI_DIRECTX_HEADERS_GIT_TAG). Bump together with nvrhi.
    REF v${VERSION}-preview
    SHA512 d5136e686581b0f2d16ad1a98d04358242342ccd86b19948f69dd03e909d960bcecd237be6d8425dcc516c2aeaa36848192a883419f2763724f3fab19e972293
    HEAD_REF main
)

vcpkg_cmake_configure(
    SOURCE_PATH ${SOURCE_PATH}
    OPTIONS -DDXHEADERS_INSTALL=ON -DDXHEADERS_BUILD_TEST=OFF -DDXHEADERS_BUILD_GOOGLE_TEST=OFF
)

vcpkg_cmake_install()
vcpkg_fixup_pkgconfig()
vcpkg_cmake_config_fixup(CONFIG_PATH share/directx-headers/cmake)

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/usage" DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
