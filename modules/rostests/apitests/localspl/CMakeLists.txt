
add_subdirectory(dll)

list(APPEND SOURCE
    service.c
    shadowfile.c
    ${REACTOS_SOURCE_DIR}/win32ss/printing/providers/localspl/shadowfile.c
    tests.c
    testlist.c)

include_directories(${REACTOS_SOURCE_DIR}/win32ss/printing/providers/localspl)
add_executable(localspl_apitest ${SOURCE})
target_link_libraries(localspl_apitest wine ${PSEH_LIB})
set_module_type(localspl_apitest win32cui)
add_importlibs(localspl_apitest advapi32 user32 winspool msvcrt kernel32 ntdll)
add_rostests_file(TARGET localspl_apitest)
