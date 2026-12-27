
add_definitions(-DWINE_NO_UNICODE_MACROS)

list(APPEND SOURCE
    browseui.c
    certmgr.c
    com_apitest.c
    combase.c
    explorerframe.c
    ieframe.c
    netcfgx.c
    netprofm.c
    netshell.c
    ole32.c
    prnfldr.c
    shdocvw.c
    shell32.c
    windows_storage.c
    winrt_appservice.c
    winrt_packagemanager.c
    winrt_composition.c
    winrt_launcher.c
    winrt_profile.c
    winrt_protectionpolicy.c
    winrt_ui.c
    zipfldr.c)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(com_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

target_link_libraries(com_apitest wine uuid)
set_module_type(com_apitest win32cui)
add_importlibs(com_apitest iphlpapi advapi32 ole32 oleaut32 shlwapi shell32 msvcrt kernel32 ntdll)
add_pch(com_apitest com_apitest.h "${PCH_SKIP_SOURCE}")
add_rostests_file(TARGET com_apitest)
