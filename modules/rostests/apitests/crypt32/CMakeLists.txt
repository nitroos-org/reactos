
list(APPEND SOURCE
    CertChainEngine.c
    CertEnumSystemStore.c
    CertEnumSystemStoreLocation.c
    ChainCaEku.c
    ChainErrors.c
    ChainKeyUsage.c
    ChainRootAdded.c
    ChainServerName.c
    ChainSources.c
    ChainTrust.c
    EmptyObjectId.c
    ProtectDataKeys.c
    RootStoreSeed.c
    UserRootStore.c
    CryptExportPublicKeyInfoFromBCryptKeyHandle.c
    CryptProtectMemory.c
    CryptTimeStamp.c
    CryptStringToBinaryStrict.c
    DecodeBufferSize.c
    DecodeCertArray.c
    DecodeLengths.c
    DecodeOcsp.c
    testlist.c)

add_executable(crypt32_apitest ${SOURCE})
target_link_libraries(crypt32_apitest wine ${PSEH_LIB})
set_module_type(crypt32_apitest win32cui)
add_importlibs(crypt32_apitest crypt32 bcrypt user32 advapi32 ws2_32 netapi32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET crypt32_apitest)
