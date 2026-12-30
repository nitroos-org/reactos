
include_directories(
    ${REACTOS_SOURCE_DIR}/drivers/wdm/audio/legacy/wdmaud
    ${REACTOS_SOURCE_DIR}/sdk/include/reactos/libs/sound)

add_executable(wdmaud_apitest wdmaud.c testlist.c precomp.h)
set_module_type(wdmaud_apitest win32cui)
target_link_libraries(wdmaud_apitest wine ${PSEH_LIB})
add_importlibs(wdmaud_apitest setupapi advapi32 msvcrt kernel32 ntdll)
add_pch(wdmaud_apitest precomp.h testlist.c)
add_rostests_file(TARGET wdmaud_apitest)
