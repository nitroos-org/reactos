
include_directories(${REACTOS_SOURCE_DIR}/base/services/w32time)

list(APPEND SOURCE
    NtpReply.c
    ${REACTOS_SOURCE_DIR}/base/services/w32time/ntpreply.c
    testlist.c)

add_executable(w32time_apitest ${SOURCE})
set_module_type(w32time_apitest win32cui)
add_importlibs(w32time_apitest ws2_32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET w32time_apitest)
