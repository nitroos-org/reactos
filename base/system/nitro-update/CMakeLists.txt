
# NitroOS update engine, verification core: a static library. This directory installs nothing; the apitests in
# modules/rostests/apitests/nitroupdate link it.
#
# The cryptography is mbedTLS (dll/3rdparty/mbedtls, the version the tree carries), compiled into the library with the
# smallest configuration that does RSA public-key verification and SHA-256 (mbedtls_config/nu_mbedtls_config.h), so the
# verifier does not depend on any system DLL that an update replaces.
set(NU_MBEDTLS_DIR ${REACTOS_SOURCE_DIR}/dll/3rdparty/mbedtls)
set(NU_MBEDTLS_SOURCE
    ${NU_MBEDTLS_DIR}/bignum.c
    ${NU_MBEDTLS_DIR}/rsa.c
    ${NU_MBEDTLS_DIR}/rsa_internal.c
    ${NU_MBEDTLS_DIR}/sha256.c
    ${NU_MBEDTLS_DIR}/platform.c
    ${NU_MBEDTLS_DIR}/platform_util.c
    ${NU_MBEDTLS_DIR}/_reactos_strsafe_wrapper.c
    ${NU_MBEDTLS_DIR}/md.c
    ${NU_MBEDTLS_DIR}/md_wrap.c
    ${NU_MBEDTLS_DIR}/oid.c
    ${NU_MBEDTLS_DIR}/asn1parse.c)

add_library(nitroupd_core STATIC
    nu_json.c
    nu_crypto.c
    nu_verify.c
    nu_plan.c
    nu_txn.c
    ${NU_MBEDTLS_SOURCE})
target_include_directories(nitroupd_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(nitroupd_core PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/mbedtls_config
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs/mbedtls)
# mbedTLS on Windows needs its string function adapter (the same definitions as dll/3rdparty/mbedtls)
target_compile_definitions(nitroupd_core PRIVATE MBEDTLS_CONFIG_FILE="nu_mbedtls_config.h" MINGW_HAS_SECURE_API CRTDLL)
if(NOT MSVC)
    set_source_files_properties(${NU_MBEDTLS_SOURCE} PROPERTIES COMPILE_FLAGS "-Wno-pointer-sign -Wno-unused-function")
endif()
target_link_libraries(nitroupd_core zlib)
add_dependencies(nitroupd_core psdk)

# Windows side: HTTP(S) transport with fail-over between mirrors, the download cache, and the view of the installed system.
# The module that links this library imports wininet, ntdll, advapi32, msvcrt and kernel32. nu_fs_win32.c is the file system backend of the
# transaction core: it is the only code that touches the system directory.
add_library(nitroupd_win32 STATIC
    nu_net.c
    nu_cache.c
    nu_sysview.c
    nu_fs_win32.c)
target_link_libraries(nitroupd_win32 nitroupd_core)
add_dependencies(nitroupd_win32 psdk)

# The same sources with the test seams compiled in (NU_TEST_HOOKS). Only rostests link this one; the update program links nitroupd_win32,
# which contains no seam: tooling/update/u2/nm-gate.sh checks the built library with nm.
add_library(nitroupd_win32_test STATIC
    nu_net.c
    nu_cache.c
    nu_sysview.c
    nu_fs_win32.c)
target_compile_definitions(nitroupd_win32_test PRIVATE NU_TEST_HOOKS)
target_link_libraries(nitroupd_win32_test nitroupd_core)
add_dependencies(nitroupd_win32_test psdk)
