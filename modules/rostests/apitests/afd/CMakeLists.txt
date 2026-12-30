
include_directories(
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers
    ${REACTOS_SOURCE_DIR}/modules/rostests/drivers/afdstub)

list(APPEND SOURCE
    AfdHelpers.c
    select.c
    eventselectsize.c
    send.c
    sendcancel.c
    sendtounbound.c
    sendbeforeconnect.c
    windowsize.c
    nonpagedwindow.c
    defensive.c
    dgramstub.c
    tcpnonadmin.c
    tcpsetinfoex.c
    tcpaoowner.c
    tcpqueryoutput.c
    tcpaccept.c
    outputprobe.c
    acceptstate.c
    acceptname.c
    g7lockbuf.c
    g7accept.c
    g7setip.c
    g7setinfoex.c
    g8net.c
    tdiaddr6.c
    ipv6addr.c
    transportname.c
    sockettoken.c
    nitrofw.c)

# fwprompt.c is COM code: it needs COBJMACROS before the first header
list(APPEND PCH_SKIP_SOURCE
    testlist.c
    fwprompt.c)

add_executable(afd_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

target_link_libraries(afd_apitest wine uuid)
set_module_type(afd_apitest win32cui)
add_importlibs(afd_apitest ws2_32 msvcrt kernel32 advapi32 netapi32 ntdll user32 ole32 oleaut32)
add_pch(afd_apitest precomp.h "${PCH_SKIP_SOURCE}")
add_dependencies(afd_apitest afdstub)
add_rostests_file(TARGET afd_apitest)

# The firewall's question about a program that listens (its own executable: COM code, no precompiled header)
add_executable(fwquestion_apitest
    fwquestion.c
    fwqtestlist.c)

target_link_libraries(fwquestion_apitest wine uuid)
set_module_type(fwquestion_apitest win32cui)
add_importlibs(fwquestion_apitest ws2_32 msvcrt kernel32 advapi32 user32 ole32 oleaut32)
add_rostests_file(TARGET fwquestion_apitest)

# listeners with a FileDescription for fwquestion_apitest fwnames
add_executable(fwquestion_desc fwqdesc.c fwqdesc.rc)
set_module_type(fwquestion_desc win32cui)
add_importlibs(fwquestion_desc ws2_32 msvcrt kernel32)
add_rostests_file(TARGET fwquestion_desc)

add_executable(fwquestion_bar fwqdesc.c fwqbar.rc)
set_module_type(fwquestion_bar win32cui)
add_importlibs(fwquestion_bar ws2_32 msvcrt kernel32)
add_rostests_file(TARGET fwquestion_bar)

# version resources whose lengths do not fit: no terminator inside the node, a node larger than the resource
add_executable(fwquestion_noterm fwqdesc.c fwqnoterm.rc)
set_module_type(fwquestion_noterm win32cui)
add_importlibs(fwquestion_noterm ws2_32 msvcrt kernel32)
add_rostests_file(TARGET fwquestion_noterm)

add_executable(fwquestion_long fwqdesc.c fwqlong.rc)
set_module_type(fwquestion_long win32cui)
add_importlibs(fwquestion_long ws2_32 msvcrt kernel32)
add_rostests_file(TARGET fwquestion_long)

add_dependencies(fwquestion_apitest fwquestion_desc fwquestion_bar fwquestion_noterm fwquestion_long)
