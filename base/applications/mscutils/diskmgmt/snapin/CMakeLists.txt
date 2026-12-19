# The Disk Management snap-in for the management console. It shows the same view window as diskmgmt.exe.
spec2def(dmsnapin.dll dmsnapin.spec)

include_directories(${CMAKE_CURRENT_SOURCE_DIR}/..)

list(APPEND SNAPIN_SOURCE
    dmsnapin.cpp
    dmcontrol.cpp
    dmsnapin.h
    dmguids.h)

file(GLOB dmsnapin_rc_deps ../res/*.*)
add_rc_deps(dmsnapin.rc ${dmsnapin_rc_deps})

add_library(dmsnapin MODULE
    ${SNAPIN_SOURCE}
    dmsnapin.rc
    ${CMAKE_CURRENT_BINARY_DIR}/dmsnapin.def)

set_module_type(dmsnapin win32dll UNICODE)
target_link_libraries(dmsnapin diskmgmt_ui diskmgmt_core mmcsnapin mmc_uuids uuid cpprt)
add_importlibs(dmsnapin user32 gdi32 advapi32 comctl32 shell32 shlwapi ole32 oleaut32 rpcrt4 msvcrt kernel32)
add_dependencies(dmsnapin psdk)
add_cd_file(TARGET dmsnapin DESTINATION reactos/system32 FOR all)
