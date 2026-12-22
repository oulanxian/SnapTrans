# Vendored quirc QR-code recognition library (ISC license, see LICENSE).
# Upstream: https://github.com/dlbeer/quirc
# Vendored at commit 92ebeb5430247769c13c7836e6855fd75b75c850 (2026-12-09);
# only lib/ sources are kept, unmodified. Built as a static library so all
# three platforms link the same decoder without a system dependency.
cmake_minimum_required(VERSION 3.21)

add_library(quirc STATIC
    lib/decode.c
    lib/identify.c
    lib/quirc.c
    lib/version_db.c
)
target_include_directories(quirc PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/lib)
set_target_properties(quirc PROPERTIES C_STANDARD 99 POSITION_INDEPENDENT_CODE ON)
if(NOT MSVC)
    target_link_libraries(quirc PUBLIC m)
endif()
