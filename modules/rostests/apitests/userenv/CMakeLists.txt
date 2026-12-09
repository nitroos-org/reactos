
list(APPEND SOURCE
    AppContainerRegisterSid.c
    AppContainerProfile.c
    CreateEnvironmentBlockNull.c
    DeleteProfile.c
    DeriveAppContainerSid.c
    GetProfileDirs.c
    LegacyProfileJunctions.c
    LoadUserProfile.c
    NetworkCatalogUpgrade.c
    ProfileSecurity.c
    ProfileTakeover.c
    ProgramDataSecurity.c
    ProgramFilesSecurity.c
    ProgramFilesRepairSwap.c
    ServiceProfiles.c
    SystemProfileSecurity.c
    testlist.c)

add_executable(userenv_apitest ${SOURCE})
target_link_libraries(userenv_apitest wine ${PSEH_LIB})
set_module_type(userenv_apitest win32cui)
add_importlibs(userenv_apitest userenv advapi32 netapi32 ole32 msvcrt kernel32)
add_rostests_file(TARGET userenv_apitest)
