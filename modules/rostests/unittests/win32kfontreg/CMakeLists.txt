
# win32k.h here is a user mode stand-in, so that the registry font loader compiles into a test
include_directories(BEFORE ${CMAKE_CURRENT_SOURCE_DIR})
include_directories(
    ${REACTOS_SOURCE_DIR}/modules/rostests/apitests/include
    ${REACTOS_SOURCE_DIR}/sdk/lib/3rdparty/freetype/include)

add_executable(win32kfontreg_unittest
    LoadFontSubstList.c
    LoadFontsInRegistry.c
    ${REACTOS_SOURCE_DIR}/win32ss/gdi/ntgdi/fontreg.c
    testlist.c)

set_module_type(win32kfontreg_unittest win32cui)
add_importlibs(win32kfontreg_unittest shlwapi msvcrt kernel32 ntdll)
add_rostests_file(TARGET win32kfontreg_unittest)
