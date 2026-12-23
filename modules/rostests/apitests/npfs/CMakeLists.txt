
list(APPEND SOURCE
    DirectoryQuery.c
    GetConnectionAttributes.c
    PipeClientInfo.c
    QueryAttributes.c
    QueryClientProcess.c
    NpfsWaitStates.c
    SecurityBuffers.c)

add_executable(npfs_apitest ${SOURCE})
set_module_type(npfs_apitest win32cui)
target_link_libraries(npfs_apitest winetestlib ${PSEH_LIB})
add_importlibs(npfs_apitest msvcrt advapi32 kernel32 ntdll)

add_rostests_file(TARGET npfs_apitest)
