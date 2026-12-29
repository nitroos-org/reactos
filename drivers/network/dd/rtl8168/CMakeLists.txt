
add_definitions(
    -DNDIS51_MINIPORT
    -DNDIS_MINIPORT_DRIVER
    -DNDIS_LEGACY_MINIPORT=1)

list(APPEND SOURCE
    rtl8168.c
    hardware.c
    info.c
    rtl8168.h)

add_library(rtl8168 MODULE ${SOURCE} rtl8168.rc)
add_pch(rtl8168 rtl8168.h SOURCE)
set_module_type(rtl8168 kernelmodedriver)
add_importlibs(rtl8168 ndis ntoskrnl hal)
add_cd_file(TARGET rtl8168 DESTINATION reactos/system32/drivers FOR all)
add_driver_inf(rtl8168 netrtl8168.inf)
