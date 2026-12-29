
include_directories(../include)

#
# NdisMSleep
#
list(APPEND NDISMSLEEP_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    NdisMSleep_drv.c)

add_library(ndismsleep_drv MODULE ${NDISMSLEEP_DRV_SOURCE})
set_module_type(ndismsleep_drv kernelmodedriver)
target_link_libraries(ndismsleep_drv kmtest_printf ${PSEH_LIB})
add_importlibs(ndismsleep_drv ndis ntoskrnl hal)
target_compile_definitions(ndismsleep_drv PRIVATE KMT_STANDALONE_DRIVER)
#add_pch(ndismsleep_drv ../include/kmt_test.h)
add_rostests_file(TARGET ndismsleep_drv)
