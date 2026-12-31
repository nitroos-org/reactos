
list(APPEND SOURCE
    SoftwareBus.c
    testlist.c)

add_executable(streamci_apitest ${SOURCE})
target_link_libraries(streamci_apitest wine)
set_module_type(streamci_apitest win32cui)
add_importlibs(streamci_apitest setupapi netapi32 advapi32 user32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET streamci_apitest)
