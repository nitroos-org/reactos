/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test list for secur32
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define STANDALONE
#include <apitest.h>

extern void func_AcquireCredentialsHandleVersions(void);
extern void func_DotNetSspi(void);
extern void func_InvalidHandles(void);
extern void func_LsaConnectUnprivileged(void);
extern void func_LsaLogonContext(void);
extern void func_NegotiateBusy(void);
extern void func_NegotiatePending(void);
extern void func_NegotiateReassembly(void);
extern void func_NegotiateSpnego(void);
extern void func_ReadConfigHandles(void);
extern void func_SchannelHandshake(void);
extern void func_SchannelServerCert(void);
extern void func_SchannelAttributes(void);
extern void func_SetCredentialsAttributes(void);
extern void func_SspiAuthIdentityExports(void);
extern void func_SspiInitRace(void);
extern void func_SchannelStaleContext(void);
extern void func_SchannelAlpn(void);
extern void func_QueryContextAttributesEx(void);
extern void func_NtlmConcurrent(void);
extern void func_NtlmFailedContext(void);
extern void func_NtlmIdentify(void);
extern void func_NtlmLocalCall(void);
extern void func_NtlmLocalCallExpiry(void);
extern void func_NtlmLoopback(void);
extern void func_NtlmServerAuthenticate(void);
extern void func_NtlmSignatureBytes(void);

const struct test winetest_testlist[] =
{
    { "AcquireCredentialsHandleVersions", func_AcquireCredentialsHandleVersions },
    { "DotNetSspi", func_DotNetSspi },
    { "InvalidHandles", func_InvalidHandles },
    { "LsaConnectUnprivileged", func_LsaConnectUnprivileged },
    { "LsaLogonContext", func_LsaLogonContext },
    { "NegotiateBusy", func_NegotiateBusy },
    { "NegotiatePending", func_NegotiatePending },
    { "NegotiateReassembly", func_NegotiateReassembly },
    { "NegotiateSpnego", func_NegotiateSpnego },
    { "ReadConfigHandles", func_ReadConfigHandles },
    { "SchannelHandshake", func_SchannelHandshake },
    { "SchannelServerCert", func_SchannelServerCert },
    { "SchannelAttributes", func_SchannelAttributes },
    { "SetCredentialsAttributes", func_SetCredentialsAttributes },
    { "SspiAuthIdentityExports", func_SspiAuthIdentityExports },
    { "SspiInitRace", func_SspiInitRace },
    { "SchannelStaleContext", func_SchannelStaleContext },
    { "SchannelAlpn", func_SchannelAlpn },

    { "QueryContextAttributesEx", func_QueryContextAttributesEx },
    { "NtlmConcurrent", func_NtlmConcurrent },
    { "NtlmFailedContext", func_NtlmFailedContext },
    { "NtlmIdentify", func_NtlmIdentify },
    { "NtlmLocalCall", func_NtlmLocalCall },
    { "NtlmLocalCallExpiry", func_NtlmLocalCallExpiry },
    { "NtlmLoopback", func_NtlmLoopback },
    { "NtlmServerAuthenticate", func_NtlmServerAuthenticate },
    { "NtlmSignatureBytes", func_NtlmSignatureBytes },
    { 0, 0 }
};
