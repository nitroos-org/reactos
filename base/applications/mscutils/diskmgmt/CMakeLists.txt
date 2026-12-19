
# The model, the collector, the layout and the writer: no window code.
list(APPEND CORE_SOURCE
    diskcollect.c
    disklayout.c
    diskmodel.c
    diskops.c
    diskmodel.h
    disklayout.h
    diskops.h)

add_library(diskmgmt_core STATIC ${CORE_SOURCE})
target_compile_definitions(diskmgmt_core PRIVATE UNICODE _UNICODE)
target_include_directories(diskmgmt_core INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
add_dependencies(diskmgmt_core psdk)

# The window code: the disk map, the dialogs, the wizards, the property sheets and the view that holds them.
list(APPEND UI_SOURCE
    actions.c
    dialogs.c
    dmview.c
    graphview.c
    props.c
    uicommon.c
    wizard.c
    diskmgmt.h
    dmview.h
    uicommon.h
    resource.h)

add_library(diskmgmt_ui STATIC ${UI_SOURCE})
target_compile_definitions(diskmgmt_ui PRIVATE UNICODE _UNICODE)
target_include_directories(diskmgmt_ui INTERFACE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(diskmgmt_ui diskmgmt_core)
add_dependencies(diskmgmt_ui psdk)

file(GLOB diskmgmt_rc_deps res/*.*)
add_rc_deps(diskmgmt.rc ${diskmgmt_rc_deps})
add_executable(diskmgmt diskmgmt.c diskmgmt.rc)
set_module_type(diskmgmt win32gui UNICODE)
target_link_libraries(diskmgmt diskmgmt_ui diskmgmt_core)
add_importlibs(diskmgmt user32 gdi32 advapi32 comctl32 shell32 shlwapi ole32 rpcrt4 msvcrt kernel32)
add_cd_file(TARGET diskmgmt DESTINATION reactos/system32 FOR all)
add_subdirectory(snapin)
