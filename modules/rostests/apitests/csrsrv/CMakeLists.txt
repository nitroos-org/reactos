
list(APPEND SOURCE
    ConsoleWaits.c
    FailedRegistration.c
    ForeignDatagram.c
    HardErrorAnswers.c
    HardErrorBox.c
    HardErrorStrings.c
    Requests.c
    ShortRequest.c
    ShortWait.c
    testlist.c)

add_executable(csrsrv_apitest ${SOURCE})
set_module_type(csrsrv_apitest win32cui)
add_importlibs(csrsrv_apitest msvcrt advapi32 kernel32 user32 ntdll)
add_rostests_file(TARGET csrsrv_apitest)
