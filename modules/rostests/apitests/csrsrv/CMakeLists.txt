
list(APPEND SOURCE
    ConsoleWaits.c
    Requests.c
    ShortRequest.c
    ShortWait.c
    testlist.c)

add_executable(csrsrv_apitest ${SOURCE})
set_module_type(csrsrv_apitest win32cui)
add_importlibs(csrsrv_apitest msvcrt kernel32 ntdll)
add_rostests_file(TARGET csrsrv_apitest)
