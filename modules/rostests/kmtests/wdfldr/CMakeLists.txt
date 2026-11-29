remove_definitions(-D_WIN32_WINNT=0x502)

#
# WdfClassBind: a KMDF client whose class library cannot be loaded
#
add_library(wdfclassbind_drv MODULE WdfClassBind_drv.c)
set_module_type(wdfclassbind_drv kmdfdriver)
target_compile_definitions(wdfclassbind_drv PRIVATE
    WDF_DEVICE_NO_WDMSEC_H _WIN32_WINNT=0x603 NTDDI_VERSION=0x06030000)
target_include_directories(wdfclassbind_drv PRIVATE
    ${REACTOS_SOURCE_DIR}/sdk/lib/drivers/wdf/shared/inc/private/common
    ${REACTOS_SOURCE_DIR}/sdk/lib/drivers/wdf/kmdf/inc/private)
target_link_libraries(wdfclassbind_drv ntoskrnl_vista ${PSEH_LIB})
add_importlibs(wdfclassbind_drv ntoskrnl hal)
add_rostests_file(TARGET wdfclassbind_drv)
