# The boot-time step of the update engine, built from its own copy of every source it links. The copy is frozen: see README.md.
set(NU_BOOT_MBEDTLS_SOURCE
    mbedtls/bignum.c
    mbedtls/rsa.c
    mbedtls/rsa_internal.c
    mbedtls/sha256.c
    mbedtls/platform.c
    mbedtls/platform_util.c
    mbedtls/md.c
    mbedtls/md_wrap.c
    mbedtls/oid.c)

add_library(nitroboot_zlib STATIC
    zlib/adler32.c
    zlib/crc32.c
    zlib/inffast.c
    zlib/inflate.c
    zlib/inftrees.c
    zlib/zutil.c)
target_include_directories(nitroboot_zlib BEFORE PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include/zlib)
target_compile_definitions(nitroboot_zlib PRIVATE NO_VIZ)
target_link_libraries(nitroboot_zlib oldnames)

add_library(nitroboot_core STATIC
    nu_json.c
    nu_crypto.c
    nu_verify.c
    nu_plan.c
    nu_txn.c
    ${NU_BOOT_MBEDTLS_SOURCE})
target_include_directories(nitroboot_core BEFORE PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(nitroboot_core BEFORE PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/mbedtls_config
    ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_definitions(nitroboot_core PRIVATE MBEDTLS_CONFIG_FILE="nu_mbedtls_config.h" MINGW_HAS_SECURE_API CRTDLL)
if(NOT MSVC)
    set_source_files_properties(${NU_BOOT_MBEDTLS_SOURCE} PROPERTIES COMPILE_FLAGS "-Wno-pointer-sign -Wno-unused-function")
endif()
target_link_libraries(nitroboot_core nitroboot_zlib)
add_dependencies(nitroboot_core psdk)

add_library(nitroboot_fs STATIC nu_fs_win32.c)
target_link_libraries(nitroboot_fs nitroboot_core)
add_dependencies(nitroboot_fs psdk)

if(NOT SYSWOW64_GUEST)
    # A native program (ntdll only) that the session manager runs before any other program of the session. It finishes the renames and
    # removals of an update that is already journaled (see nu_bootrec.c). It is installed, and registered in the session manager's list,
    # only when the build is given a pinned root.
    add_executable(nitro-bootrec WIN32 nu_bootrec.c)
    set_module_type(nitro-bootrec nativecui)
    target_link_libraries(nitro-bootrec nt nitroboot_fs)
    add_importlibs(nitro-bootrec ntdll)
    if(NITRO_UPDATE_ROOT)
        add_cd_file(TARGET nitro-bootrec DESTINATION reactos/system32 FOR all)
    endif()
endif()
