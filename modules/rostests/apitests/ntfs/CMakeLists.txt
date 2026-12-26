
list(APPEND SOURCE
    access.c
    attrs.c
    bigdir.c
    delete.c
    deleteopen.c
    dirgrow.c
    failwrite.c
    fullvol.c
    flushhome.c
    inherit.c
    normname.c
    notify.c
    pagingwrite.c
    ranges.c
    recreuse.c
    relopen.c
    reparse.c
    sparse.c
    special.c
    streams.c
    streamdelete.c
    twin.c
    upcase.c
    util.c
    volume.c)

list(APPEND PCH_SKIP_SOURCE
    testlist.c)

add_executable(ntfs_apitest
    ${SOURCE}
    ${PCH_SKIP_SOURCE})

target_link_libraries(ntfs_apitest wine ${PSEH_LIB})
set_module_type(ntfs_apitest win32cui)
add_importlibs(ntfs_apitest advapi32 netapi32 msvcrt kernel32 ntdll)
add_pch(ntfs_apitest precomp.h "${PCH_SKIP_SOURCE}")
add_rostests_file(TARGET ntfs_apitest)
