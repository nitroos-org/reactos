
include_directories(../../include)
add_library(keapclost_drv MODULE ../../kmtest_drv/kmtest_standalone.c KeApcLost_drv.c)
set_module_type(keapclost_drv kernelmodedriver)
target_link_libraries(keapclost_drv kmtest_printf ${PSEH_LIB})
add_importlibs(keapclost_drv ntoskrnl hal)
target_compile_definitions(keapclost_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET keapclost_drv)
