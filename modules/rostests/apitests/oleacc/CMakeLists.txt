list(APPEND SOURCE
    OleaccLresultObject.c
    OleaccStandardControls.c
    OleaccWindowObject.c
    OleaccWindowParts.c
    testlist.c)

add_executable(oleacc_apitest ${SOURCE})
set_module_type(oleacc_apitest win32cui)
target_link_libraries(oleacc_apitest uuid)
add_importlibs(oleacc_apitest oleacc ole32 oleaut32 user32 msvcrt kernel32)
add_rostests_file(TARGET oleacc_apitest)
