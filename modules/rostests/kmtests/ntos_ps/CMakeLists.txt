include_directories(../include)

#
# PsExitCallback
#
list(APPEND PSEXITCALLBACK_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    PsExitCallback_drv.c)

add_library(psexitcallback_drv MODULE ${PSEXITCALLBACK_DRV_SOURCE})
set_module_type(psexitcallback_drv kernelmodedriver)
target_link_libraries(psexitcallback_drv kmtest_printf ${PSEH_LIB})
add_importlibs(psexitcallback_drv ntoskrnl hal)
target_compile_definitions(psexitcallback_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET psexitcallback_drv)

# The child process of the test: GUI threads with a callback routine of its own after user32's
add_executable(psexitcallback_child PsExitCallback_child.c)
target_include_directories(psexitcallback_child PRIVATE ${REACTOS_SOURCE_DIR}/win32ss/include)
set_module_type(psexitcallback_child win32cui)
add_importlibs(psexitcallback_child user32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET psexitcallback_child)

#
# PsExitStatus
#
list(APPEND PSEXITSTATUS_DRV_SOURCE
    ../kmtest_drv/kmtest_standalone.c
    PsExitStatus_drv.c)

add_library(psexitstatus_drv MODULE ${PSEXITSTATUS_DRV_SOURCE})
set_module_type(psexitstatus_drv kernelmodedriver)
target_link_libraries(psexitstatus_drv kmtest_printf ${PSEH_LIB})
add_importlibs(psexitstatus_drv ntoskrnl hal)
target_compile_definitions(psexitstatus_drv PRIVATE KMT_STANDALONE_DRIVER)
add_rostests_file(TARGET psexitstatus_drv)

# The child process of the test; on a 64-bit system the i386 build of it runs next to kmtest.exe as
# psexitstatus_child32.exe (a WoW64 process)
add_executable(psexitstatus_child PsExitStatus_child.c)
set_module_type(psexitstatus_child win32cui)
add_importlibs(psexitstatus_child msvcrt kernel32)
add_rostests_file(TARGET psexitstatus_child)
