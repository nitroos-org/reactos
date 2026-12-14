# SPDX-License-Identifier: GPL-2.0-only
# Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>

set(REFS ${REACTOS_SOURCE_DIR}/drivers/filesystems/refs)
include_directories(${REFS})
add_executable(refsutil refsutil.c ${REFS}/core/refs_sha256.c)
set_module_type(refsutil win32cui UNICODE)
target_link_libraries(refsutil refscore refszstd btrfslib)
add_importlibs(refsutil msvcrt kernel32 ntdll)
# Staged for the "ReFS (read-only, beta)" Optional Features entry (drivers/filesystems/refs/refs.ini), not installed by itself
add_cd_file(TARGET refsutil DESTINATION reactos/Featmgr/Payload/refs FOR all)
if(ENABLE_ROSTESTS)
    add_executable(refsfixture refsutil.c ${REFS}/core/refs_sha256.c)
    target_compile_definitions(refsfixture PRIVATE REFS_FIXTURE)
    set_module_type(refsfixture win32cui UNICODE)
    target_link_libraries(refsfixture refscore refszstd btrfslib)
    add_importlibs(refsfixture msvcrt kernel32 ntdll)
endif()
