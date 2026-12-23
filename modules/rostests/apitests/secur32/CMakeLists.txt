
list(APPEND SOURCE
    AcquireCredentialsHandleVersions.c
    DotNetSspi.c
    InvalidHandles.c
    LsaConnectUnprivileged.c
    LsaLogonContext.c
    NegotiateBusy.c
    NegotiatePending.c
    NegotiateReassembly.c
    NegotiateSpnego.c
    ReadConfigHandles.c
    SchannelHandshake.c
    SchannelServerCert.c
    SchannelAttributes.c
    SetCredentialsAttributes.c
    SspiAuthIdentityExports.c
    SspiInitRace.c
    SchannelStaleContext.c
    SchannelAlpn.c
    QueryContextAttributesEx.c
    NtlmConcurrent.c
    NtlmFailedContext.c
    NtlmIdentify.c
    NtlmLocalCall.c
    NtlmLoopback.c
    NtlmServerAuthenticate.c
    NtlmSignatureBytes.c
    testlist.c)

add_executable(secur32_apitest ${SOURCE})
target_link_libraries(secur32_apitest wine)
set_module_type(secur32_apitest win32cui)
add_importlibs(secur32_apitest secur32 crypt32 advapi32 netapi32 ws2_32 msvcrt kernel32 ntdll)
add_rostests_file(TARGET secur32_apitest)
