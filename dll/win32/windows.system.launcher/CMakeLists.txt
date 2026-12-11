
spec2def(windows.system.launcher.dll windows.system.launcher.spec)

list(APPEND SOURCE
    main.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.system.launcher_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/windows.system.launcher.def)

add_library(windows.system.launcher MODULE ${SOURCE})
set_module_type(windows.system.launcher win32dll UNICODE ENTRYPOINT DllMain 12)
target_link_libraries(windows.system.launcher uuid wine)
add_importlibs(windows.system.launcher shell32 advapi32 combase ole32 msvcrt kernel32 ntdll)
add_dependencies(windows.system.launcher psdk)
add_cd_file(TARGET windows.system.launcher DESTINATION reactos/system32 FOR all)
