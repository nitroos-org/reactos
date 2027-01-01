
include_directories(${REACTOS_SOURCE_DIR}/drivers/storage/vcdrom)
include_directories(${REACTOS_SOURCE_DIR}/drivers/filesystems/btrfs)

list(APPEND SOURCE
    BtrfsRequests.c
    DriverAccess.c
    DvdKeyRequests.c
    FatBootSector.c
    IsoMount.c
    UdfRemoval.c
    testlist.c)

add_executable(virtdisk_apitest ${SOURCE})
target_link_libraries(virtdisk_apitest wine ${PSEH_LIB})
set_module_type(virtdisk_apitest win32cui)
add_importlibs(virtdisk_apitest virtdisk psapi user32 advapi32 shell32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET virtdisk_apitest)
