
include_directories(../include)

#
# IoCreateFile
#
list(APPEND IOCREATEFILE_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoCreateFile_drv.c)

add_library(iocreatefile_drv MODULE ${IOCREATEFILE_DRV_SOURCE})
set_module_type(iocreatefile_drv kernelmodedriver)
target_link_libraries(iocreatefile_drv kmtest_printf ${PSEH_LIB})
add_importlibs(iocreatefile_drv ntoskrnl hal)
target_compile_definitions(iocreatefile_drv PRIVATE KMT_STANDALONE_DRIVER)
#add_pch(iocreatefile_drv ../include/kmt_test.h)
add_rostests_file(TARGET iocreatefile_drv)

#
# IoCreateFileEx
#
list(APPEND IOCREATEFILEEX_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoCreateFileEx_drv.c)

add_library(iocreatefileex_drv MODULE ${IOCREATEFILEEX_DRV_SOURCE})
set_module_type(iocreatefileex_drv kernelmodedriver)
target_link_libraries(iocreatefileex_drv kmtest_printf ${PSEH_LIB})
add_importlibs(iocreatefileex_drv ntoskrnl hal)
target_compile_definitions(iocreatefileex_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET iocreatefileex_drv)

#
# IoDeviceObject
#
list(APPEND IODEVICEOBJECT_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoDeviceObject_drv.c)

add_library(iodeviceobject_drv MODULE ${IODEVICEOBJECT_DRV_SOURCE})
set_module_type(iodeviceobject_drv kernelmodedriver)
target_link_libraries(iodeviceobject_drv kmtest_printf ${PSEH_LIB})
add_importlibs(iodeviceobject_drv ntoskrnl hal)
target_compile_definitions(iodeviceobject_drv PRIVATE KMT_STANDALONE_DRIVER)
#add_pch(iodeviceobject_drv ../include/kmt_test.h)
add_rostests_file(TARGET iodeviceobject_drv)

#
# IoDriverEntryFail: a driver whose DriverEntry fails
#
add_library(iodriverentryfail_drv MODULE IoDriverEntryFail_drv.c)
set_module_type(iodriverentryfail_drv kernelmodedriver)
add_importlibs(iodriverentryfail_drv ntoskrnl hal)
add_rostests_file(TARGET iodriverentryfail_drv)

#
# IoFileAttached
#
list(APPEND IOFILEATTACHED_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoFileAttached_drv.c)

add_library(iofileattached_drv MODULE ${IOFILEATTACHED_DRV_SOURCE})
set_module_type(iofileattached_drv kernelmodedriver)
target_link_libraries(iofileattached_drv kmtest_printf ${PSEH_LIB})
add_importlibs(iofileattached_drv ntoskrnl hal)
target_compile_definitions(iofileattached_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET iofileattached_drv)

#
# IoHelper
#
list(APPEND IOHELPER_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoHelper_drv.c)

add_library(iohelper_drv MODULE ${IOHELPER_DRV_SOURCE})
set_module_type(iohelper_drv kernelmodedriver)
target_link_libraries(iohelper_drv kmtest_printf ${PSEH_LIB})
add_importlibs(iohelper_drv ntoskrnl hal)
target_compile_definitions(iohelper_drv PRIVATE KMT_STANDALONE_DRIVER)
#add_pch(iohelper_drv ../include/kmt_test.h)
add_rostests_file(TARGET iohelper_drv)

#
# IoPnpRemove: a PnP driver which deletes its last device in IRP_MN_REMOVE_DEVICE
#
list(APPEND IOPNPREMOVE_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoPnpRemove_drv.c)

add_library(iopnpremove_drv MODULE ${IOPNPREMOVE_DRV_SOURCE})
set_module_type(iopnpremove_drv kernelmodedriver)
target_link_libraries(iopnpremove_drv kmtest_printf ${PSEH_LIB})
add_importlibs(iopnpremove_drv ntoskrnl hal)
target_compile_definitions(iopnpremove_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET iopnpremove_drv)

#
# IoPnpGoneChild: PnP calls on a child PDO that its bus no longer reports
#
list(APPEND IOPNPGONECHILD_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoPnpGoneChild_drv.c)

add_library(iopnpgonechild_drv MODULE ${IOPNPGONECHILD_DRV_SOURCE})
set_module_type(iopnpgonechild_drv kernelmodedriver)
target_link_libraries(iopnpgonechild_drv kmtest_printf ${PSEH_LIB})
add_importlibs(iopnpgonechild_drv ntoskrnl hal)
target_compile_definitions(iopnpgonechild_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET iopnpgonechild_drv)

#
# IoThreadExitIrp: a request built for a thread during the close of its process's handles
#
list(APPEND IOTHREADEXITIRP_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoThreadExitIrp_drv.c)

add_library(iothreadexitirp_drv MODULE ${IOTHREADEXITIRP_DRV_SOURCE})
set_module_type(iothreadexitirp_drv kernelmodedriver)
target_link_libraries(iothreadexitirp_drv kmtest_printf ${PSEH_LIB})
add_importlibs(iothreadexitirp_drv ntoskrnl hal)
target_compile_definitions(iothreadexitirp_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET iothreadexitirp_drv)

#
# IoPnpVolumeRemove: the removal requests of a disk with a mounted volume
#
list(APPEND IOPNPVOLUMEREMOVE_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoPnpVolumeRemove_drv.c)

add_library(iopnpvolumeremove_drv MODULE ${IOPNPVOLUMEREMOVE_DRV_SOURCE})
set_module_type(iopnpvolumeremove_drv kernelmodedriver)
target_link_libraries(iopnpvolumeremove_drv kmtest_printf ${PSEH_LIB})
add_importlibs(iopnpvolumeremove_drv ntoskrnl hal)
target_compile_definitions(iopnpvolumeremove_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET iopnpvolumeremove_drv)

#
# IoIs32bitProcess
#
list(APPEND IOIS32BITPROCESS_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoIs32bitProcess_drv.c)

add_library(iois32bitprocess_drv MODULE ${IOIS32BITPROCESS_DRV_SOURCE})
set_module_type(iois32bitprocess_drv kernelmodedriver)
target_link_libraries(iois32bitprocess_drv kmtest_printf ${PSEH_LIB})
add_importlibs(iois32bitprocess_drv ntoskrnl hal)
target_compile_definitions(iois32bitprocess_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET iois32bitprocess_drv)

# The client kmtest.exe runs as a WoW64 process: the i386 build of it, installed next to the 64-bit
# kmtest.exe as iois32bitprocess_client32.exe
add_executable(iois32bitprocess_client IoIs32bitProcess_client.c)
set_module_type(iois32bitprocess_client win32cui)
add_importlibs(iois32bitprocess_client msvcrt kernel32 ntdll)
target_compile_definitions(iois32bitprocess_client PRIVATE NTDDI_VERSION=NTDDI_WS03SP1)
add_rostests_file(TARGET iois32bitprocess_client)

#
# IoReadWrite
#
list(APPEND IOREADWRITE_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    IoReadWrite_drv.c)

add_library(ioreadwrite_drv MODULE ${IOREADWRITE_DRV_SOURCE})
set_module_type(ioreadwrite_drv kernelmodedriver)
target_link_libraries(ioreadwrite_drv kmtest_printf ${PSEH_LIB})
add_importlibs(ioreadwrite_drv ntoskrnl hal)
target_compile_definitions(ioreadwrite_drv PRIVATE KMT_STANDALONE_DRIVER)
#add_pch(ioreadwrite_drv ../include/kmt_test.h)
add_rostests_file(TARGET ioreadwrite_drv)
