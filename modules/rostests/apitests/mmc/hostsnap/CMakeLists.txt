
# A snap-in for the end to end test of the console program: it logs what the host does, saves, and closes the console
spec2def(mmchostsnap.dll hostsnap.spec ADD_IMPORTLIB)

list(APPEND HOSTSNAP_SOURCE
    hostsnap.cpp
    ${CMAKE_CURRENT_BINARY_DIR}/mmchostsnap_stubs.c
    ${CMAKE_CURRENT_BINARY_DIR}/mmchostsnap.def)

add_library(mmchostsnap MODULE ${HOSTSNAP_SOURCE})
set_module_type(mmchostsnap win32dll)
target_link_libraries(mmchostsnap mmc_uuids uuid cpprt)
add_importlibs(mmchostsnap ole32 user32 msvcrt kernel32)
add_dependencies(mmchostsnap psdk)
add_rostests_file(TARGET mmchostsnap)
