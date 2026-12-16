
list(APPEND SOURCE
    cmd.c
    color.c
    echoenc.c
    exitb.c
    fc.c
    search.c
    setp.c
    pipe.c
    ftype.c
    mklink.c
    mkdir.c
    modecon.c
    dirdenied.c
    dirstreams.c
    dirreparse.c
    direxit.c
    prompt.c
    ren.c
    start.c
    typefail.c
    lockedrange.c
    moreeol.c
    copyeof.c
    utf16.c
    missing.c
    movemsg.c
    copyjoin.c
    blanks.c
    copyself.c
    dirgroups.c
    dirwide.c
    copyprompt.c
    pathquote.c
    callprog.c
    blockparen.c
    typeperf.c
    testlist.c)

add_executable(cmd_apitest ${SOURCE})
target_link_libraries(cmd_apitest wine ${PSEH_LIB})
set_module_type(cmd_apitest win32cui)
add_importlibs(cmd_apitest advapi32 shlwapi msvcrt kernel32)
add_rostests_file(TARGET cmd_apitest)

add_executable(cmd_start_probe start_probe.c)
set_module_type(cmd_start_probe win32cui UNICODE)
add_importlibs(cmd_start_probe msvcrt kernel32)
add_rostests_file(TARGET cmd_start_probe SUBDIR testdata)
add_dependencies(cmd_apitest cmd_start_probe)

add_executable(cmd_search_probe search_probe.c)
set_module_type(cmd_search_probe win32cui UNICODE)
add_importlibs(cmd_search_probe msvcrt kernel32)
add_rostests_file(TARGET cmd_search_probe SUBDIR testdata)
add_dependencies(cmd_apitest cmd_search_probe)

add_executable(cmd_pipe_probe pipe_probe.c)
set_module_type(cmd_pipe_probe win32cui UNICODE)
add_importlibs(cmd_pipe_probe msvcrt kernel32)
add_rostests_file(TARGET cmd_pipe_probe SUBDIR testdata)
add_dependencies(cmd_apitest cmd_pipe_probe)

add_rostests_file(FILE ${CMAKE_CURRENT_SOURCE_DIR}/blockparen.expected SUBDIR testdata)
