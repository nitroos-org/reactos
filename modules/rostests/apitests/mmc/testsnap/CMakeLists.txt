
spec2def(mmctestsnap.dll mmctestsnap.spec)

list(APPEND SOURCE
    actions.cpp
    dllmain.cpp
    log.cpp
    ocx.cpp
    script.cpp
    snapin.cpp
    testsnap.h
    mmctestsnap.h)

add_library(mmctestsnap MODULE
    ${SOURCE}
    mmctestsnap.spec
    ${CMAKE_CURRENT_BINARY_DIR}/mmctestsnap.def)

set_module_type(mmctestsnap win32dll UNICODE)
target_link_libraries(mmctestsnap mmcsnapin atl_classes uuid mmc_uuids cpprt)
add_importlibs(mmctestsnap ole32 oleaut32 advapi32 user32 gdi32 msvcrt kernel32)
add_dependencies(mmctestsnap psdk)
# a test helper: it is installed with the tests, never on the product CD
add_rostests_file(TARGET mmctestsnap)
