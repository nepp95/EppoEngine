cmake_minimum_required(VERSION 3.20)
project(bc7enc_rdo CXX)

set(SOURCE_ROOT "${CMAKE_CURRENT_LIST_DIR}/..")

add_library(bc7enc_rdo STATIC
    "${SOURCE_ROOT}/bc7enc.cpp"
    "${SOURCE_ROOT}/bc7decomp.cpp"
    "${SOURCE_ROOT}/rgbcx.cpp"
)
target_compile_features(bc7enc_rdo PRIVATE cxx_std_11)
set_target_properties(bc7enc_rdo PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT MSVC)
    target_compile_options(bc7enc_rdo PRIVATE -fno-strict-aliasing)
endif()

install(TARGETS bc7enc_rdo ARCHIVE DESTINATION lib)
install(FILES
    "${SOURCE_ROOT}/bc7enc.h"
    "${SOURCE_ROOT}/bc7decomp.h"
    "${SOURCE_ROOT}/rgbcx.h"
    DESTINATION include/bc7enc_rdo
)
