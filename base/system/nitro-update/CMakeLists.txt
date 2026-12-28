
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
    nu_fs_win32.c
    nu_lock.c)
target_link_libraries(nitroupd_win32 nitroupd_core)
add_dependencies(nitroupd_win32 psdk)

# The same sources with the test seams compiled in (NU_TEST_HOOKS). Only rostests link this one; the update program links nitroupd_win32,
# which contains no seam: tooling/update/u2/nm-gate.sh checks the built library with nm.
add_library(nitroupd_win32_test STATIC
    nu_net.c
    nu_cache.c
    nu_sysview.c
    nu_fs_win32.c
    nu_lock.c)
target_compile_definitions(nitroupd_win32_test PRIVATE NU_TEST_HOOKS)
target_link_libraries(nitroupd_win32_test nitroupd_core)
add_dependencies(nitroupd_win32_test psdk)

# The update program. It is a NATIVE program on every image: the nested 32-bit build of a 64-bit image (SYSWOW64_GUEST) does not build it, and the
# list of the files that go into SysWOW64 must not name it (a 32-bit copy would see the redirected system directory and write into it).
# It is built everywhere else but installed only when the build is given a pinned root, NITRO_UPDATE_ROOT (a file); then it is also registered as
# the auto-start service that finishes an interrupted update at boot (boot/bootdata/hivenitroupd.inf).
file(STRINGS ${REACTOS_SOURCE_DIR}/boot/bootdata/packages/syswow64.lst _nu_wow_lines REGEX "nitro-update")
if(_nu_wow_lines)
    message(FATAL_ERROR "nitro-update must not be listed in syswow64.lst: it is a native program, never a SysWOW64 one")
endif()
if(NOT SYSWOW64_GUEST)
    add_executable(nitro-update nitro-update.c)
    set_module_type(nitro-update win32cui UNICODE)
    target_link_libraries(nitro-update nitroupd_win32)
    add_importlibs(nitro-update ntdll advapi32 msvcrt kernel32)
    if(NITRO_UPDATE_ROOT)
        if(NOT EXISTS "${NITRO_UPDATE_ROOT}")
            message(FATAL_ERROR "NITRO_UPDATE_ROOT is set to '${NITRO_UPDATE_ROOT}', which is not a file")
        endif()
        add_cd_file(TARGET nitro-update DESTINATION reactos/system32 FOR all)
    endif()

    # The boot-time step: a native program (ntdll only) that the session manager runs before any other program of the session. It finishes the
    # renames and removals of an update that is already journaled (see nu_bootrec.c). Like the program above it is installed, and registered in
    # the session manager's list, only when the build is given a pinned root.
    add_executable(nitro-bootrec WIN32 nu_bootrec.c)
    set_module_type(nitro-bootrec nativecui)
    target_link_libraries(nitro-bootrec nt nitroupd_win32)
    add_importlibs(nitro-bootrec ntdll)
    if(NITRO_UPDATE_ROOT)
        add_cd_file(TARGET nitro-bootrec DESTINATION reactos/system32 FOR all)
    endif()
endif()
