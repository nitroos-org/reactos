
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
    nu_state.c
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
    nu_lock.c
    nu_cmd.c)
target_link_libraries(nitroupd_win32 nitroupd_core)
add_dependencies(nitroupd_win32 psdk)

# The same sources with the test seams compiled in (NU_TEST_HOOKS). Only rostests link this one; the update program links nitroupd_win32,
# which contains no seam: tooling/update/u2/nm-gate.sh checks the built library with nm.
add_library(nitroupd_win32_test STATIC
    nu_net.c
    nu_cache.c
    nu_sysview.c
    nu_fs_win32.c
    nu_lock.c
    nu_cmd.c)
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
    add_importlibs(nitro-update wininet ntdll advapi32 msvcrt kernel32)
    if(NITRO_UPDATE_ROOT)
        if(NOT EXISTS "${NITRO_UPDATE_ROOT}")
            message(FATAL_ERROR "NITRO_UPDATE_ROOT is set to '${NITRO_UPDATE_ROOT}', which is not a file")
        endif()
        # The root is built into the program (the bytes of the file, as a C array): the program trusts that root and no other, and nothing on the
        # disk can change it. The header is written only when its text changes. The default build has no root: the program then refuses every
        # command that needs a mirror.
        file(READ "${NITRO_UPDATE_ROOT}" _nu_root_hex HEX)
        if("${_nu_root_hex}" STREQUAL "")
            message(FATAL_ERROR "NITRO_UPDATE_ROOT '${NITRO_UPDATE_ROOT}' is an empty file")
        endif()
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _nu_root_c "${_nu_root_hex}")
        set(_nu_root_h "static const unsigned char nu_pinned_root[] = { ${_nu_root_c} };\n")
        set(_nu_root_hf "${CMAKE_CURRENT_BINARY_DIR}/nu_pinned_root.h")
        set(_nu_root_old "")
        if(EXISTS "${_nu_root_hf}")
            file(READ "${_nu_root_hf}" _nu_root_old)
        endif()
        if(NOT "${_nu_root_old}" STREQUAL "${_nu_root_h}")
            file(WRITE "${_nu_root_hf}" "${_nu_root_h}")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NITRO_UPDATE_ROOT}")
        # The release number of this image, the same number as the sequence of the release published from it: the program never installs an older
        # release, on a fresh installation too, where no earlier update has left a record.
        string(LENGTH "${NITRO_UPDATE_SEQ}" _nu_seq_len)
        if(NOT "${NITRO_UPDATE_SEQ}" MATCHES "^[1-9][0-9]*$" OR _nu_seq_len GREATER 18)
            message(FATAL_ERROR "NITRO_UPDATE_ROOT needs NITRO_UPDATE_SEQ, the release number of this image (a positive integer), not '${NITRO_UPDATE_SEQ}'")
        endif()
        target_compile_definitions(nitro-update PRIVATE NU_IMAGE_SEQ=${NITRO_UPDATE_SEQ}LL)
        # The channel this image follows when a command names none. A build for testing releases names "test" here.
        set(NITRO_UPDATE_CHANNEL "stable" CACHE STRING "Update channel of the image")
        string(LENGTH "${NITRO_UPDATE_CHANNEL}" _nu_chan_len)
        if(NOT "${NITRO_UPDATE_CHANNEL}" MATCHES "^[a-z0-9-]+$" OR _nu_chan_len GREATER 32)
            message(FATAL_ERROR "NITRO_UPDATE_CHANNEL must be 1 to 32 of a-z, 0-9 and '-', not '${NITRO_UPDATE_CHANNEL}'")
        endif()
        target_compile_definitions(nitro-update PRIVATE NU_IMAGE_CHANNEL="${NITRO_UPDATE_CHANNEL}")
        # The time of this image: channel metadata signed before it is refused. The releases of one series are built with one SOURCE_DATE_EPOCH,
        # so that their kernels are byte identical; NITRO_UPDATE_IMAGE_TIME gives each image its own time. Without it the source date is taken.
        set(NITRO_UPDATE_IMAGE_TIME "" CACHE STRING "Time of this image, seconds since 1970 (default: SOURCE_DATE_EPOCH)")
        set(_nu_time "${NITRO_UPDATE_IMAGE_TIME}")
        if("${_nu_time}" STREQUAL "")
            set(_nu_time "$ENV{SOURCE_DATE_EPOCH}")
            message(STATUS "nitro-update: NITRO_UPDATE_IMAGE_TIME is not set, the time of the image is SOURCE_DATE_EPOCH (${_nu_time})")
        endif()
        string(LENGTH "${_nu_time}" _nu_time_len)
        if(NOT "${_nu_time}" MATCHES "^[1-9][0-9]*$" OR _nu_time_len GREATER 18)
            message(FATAL_ERROR "NITRO_UPDATE_ROOT needs the time of the image in seconds since 1970 (NITRO_UPDATE_IMAGE_TIME or SOURCE_DATE_EPOCH), not '${_nu_time}'")
        endif()
        target_compile_definitions(nitro-update PRIVATE NU_IMAGE_TIME=${_nu_time}LL)
        target_include_directories(nitro-update PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
        target_compile_definitions(nitro-update PRIVATE NU_HAVE_PINNED_ROOT)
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
