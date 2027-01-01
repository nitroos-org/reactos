
list(APPEND SOURCE
    CertificateAnswer.c
    ControlInstall.c
    HttpError.c
    RedirectedPost.c
    RefusedRedirect.c
    SecureRedirect.c
    TaskQueue.c
    testlist.c)

add_executable(urlmon_apitest ${SOURCE})
set_module_type(urlmon_apitest win32cui)
target_link_libraries(urlmon_apitest tlsserver uuid)
add_importlibs(urlmon_apitest urlmon ws2_32 ole32 advapi32 user32 msvcrt kernel32)
add_rostests_file(TARGET urlmon_apitest)
add_importlibs(urlmon_apitest wininet)
