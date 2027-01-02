# SPDX-License-Identifier: MIT
# Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>

list(APPEND SOURCE
    calc.c
    edid.c
    hw.c
    intelgfx.c
    pch.c
    system.c)

add_library(intelgfx MODULE ${SOURCE} intelgfx.rc)
set_module_type(intelgfx kernelmodedriver)
add_importlibs(intelgfx videoprt ntoskrnl hal)
target_link_libraries(intelgfx libcntpr)
add_cd_file(TARGET intelgfx DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(intelgfx intelgfx.inf)
