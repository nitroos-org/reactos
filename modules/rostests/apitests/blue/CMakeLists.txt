
include_directories(${REACTOS_SOURCE_DIR}/sdk/include/reactos/drivers)

add_executable(blue_apitest BlueScreen.c)
set_module_type(blue_apitest win32cui)
target_link_libraries(blue_apitest winetestlib)
add_importlibs(blue_apitest advapi32 msvcrt kernel32 ntdll)

add_rostests_file(TARGET blue_apitest)
