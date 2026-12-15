# SPDX-License-Identifier: GPL-2.0-only
# Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>

add_executable(refs_apitest refs.c testlist.c)
target_link_libraries(refs_apitest wine)
set_module_type(refs_apitest win32cui)
add_importlibs(refs_apitest advapi32 netapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET refs_apitest)
