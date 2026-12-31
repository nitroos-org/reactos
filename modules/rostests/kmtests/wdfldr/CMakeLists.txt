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

#
# WdfClassUnlink: a class library that really binds, and a KMDF client that binds to it and unbinds again
#
# The client is built twice from one source: the test keeps one copy bound while it starts and stops the other.
foreach(_wdfunl wdfclassunlink_lib wdfclassunlink_drv wdfclassunlink_anchor)
    if(_wdfunl STREQUAL "wdfclassunlink_lib")
        add_library(${_wdfunl} MODULE WdfClassUnlink_lib.c)
    else()
        add_library(${_wdfunl} MODULE WdfClassUnlink_drv.c)
    endif()
    # plain kernel drivers: a KMDF driver image is flagged as a WDM driver and is not stopped on request
    set_module_type(${_wdfunl} kernelmodedriver)
    target_compile_definitions(${_wdfunl} PRIVATE
        WDF_DEVICE_NO_WDMSEC_H _WIN32_WINNT=0x603 NTDDI_VERSION=0x06030000
        __WDF_MAJOR_VERSION=1 __WDF_MINOR_VERSION=17 __WDF_BUILD_NUMBER=7600)
    target_include_directories(${_wdfunl} PRIVATE
        ${REACTOS_SOURCE_DIR}/sdk/include/wdf/kmdf/1.17
        ${REACTOS_SOURCE_DIR}/sdk/lib/drivers/wdf/shared/inc/private/common
        ${REACTOS_SOURCE_DIR}/sdk/lib/drivers/wdf/kmdf/inc/private)
    target_link_libraries(${_wdfunl} ntoskrnl_vista ${PSEH_LIB})
    add_importlibs(${_wdfunl} wdfldr ntoskrnl hal)
    add_rostests_file(TARGET ${_wdfunl})
endforeach()

#
# WdfDeviceSecurity: a KMDF driver with devices of different security
#
add_library(wdfdevicesecurity_drv MODULE WdfDeviceSecurity_drv.c)
set_module_type(wdfdevicesecurity_drv kmdfdriver)
target_link_libraries(wdfdevicesecurity_drv ntoskrnl_vista ${PSEH_LIB})
add_importlibs(wdfdevicesecurity_drv ntoskrnl hal)
add_rostests_file(TARGET wdfdevicesecurity_drv)
