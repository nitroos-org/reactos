/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     RpcBindingSetAuthInfoEx takes HTTP credentials with an authentication scheme, on ncacn_http only
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (19041, 64 and 32 bit): RPC_S_OK for ncacn_http, and RPC_S_INVALID_ARG without a scheme on
 * every protocol sequence. With a scheme on another protocol sequence the process dies in the call there; the
 * documentation of RPC_SECURITY_QOS_V2 says RPC_S_INVALID_ARG. That call is not made on Windows.
 */

#include <apitest.h>

#include <windows.h>
#include <rpc.h>
#include <rpcdce.h>

static RPC_STATUS SetCredentials(RPC_BINDING_HANDLE Binding, BOOL Unicode, BOOL WithScheme)
{
    static WCHAR StringW[] = L"name";
    static char StringA[] = "name";
    ULONG Scheme = RPC_C_HTTP_AUTHN_SCHEME_NTLM;
    SEC_WINNT_AUTH_IDENTITY_W Identity;
    RPC_HTTP_TRANSPORT_CREDENTIALS_W Http;
    RPC_SECURITY_QOS_V2_W Qos;

    ZeroMemory(&Identity, sizeof(Identity));
    Identity.User = Identity.Domain = Identity.Password = Unicode ? (unsigned short *)StringW : (unsigned short *)StringA;
    Identity.UserLength = Identity.DomainLength = Identity.PasswordLength = 4;
    Identity.Flags = Unicode ? SEC_WINNT_AUTH_IDENTITY_UNICODE : SEC_WINNT_AUTH_IDENTITY_ANSI;
    ZeroMemory(&Http, sizeof(Http));
    Http.TransportCredentials = &Identity;
    Http.Flags = RPC_C_HTTP_FLAG_USE_SSL;
    Http.AuthenticationTarget = RPC_C_HTTP_AUTHN_TARGET_SERVER;
    Http.NumberOfAuthnSchemes = WithScheme ? 1 : 0;
    Http.AuthnSchemes = WithScheme ? &Scheme : NULL;
    ZeroMemory(&Qos, sizeof(Qos));
    Qos.Version = 2;
    Qos.ImpersonationType = RPC_C_IMP_LEVEL_IMPERSONATE;
    Qos.AdditionalSecurityInfoType = RPC_C_AUTHN_INFO_TYPE_HTTP;
    Qos.u.HttpCredentials = &Http;
    if (Unicode)
        return RpcBindingSetAuthInfoExW(Binding, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, NULL,
                                        RPC_C_AUTHZ_NONE, (RPC_SECURITY_QOS *)&Qos);
    return RpcBindingSetAuthInfoExA(Binding, NULL, RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, NULL,
                                    RPC_C_AUTHZ_NONE, (RPC_SECURITY_QOS *)&Qos);
}

static ULONG Level(RPC_BINDING_HANDLE Binding)
{
    ULONG AuthnLevel = 0xdead;

    RpcBindingInqAuthInfoW(Binding, NULL, &AuthnLevel, NULL, NULL, NULL);
    return AuthnLevel;
}

START_TEST(HttpCredentialsBinding)
{
    static const WCHAR *const Bindings[] =
    {
        L"ncacn_http:127.0.0.1[593]", L"ncacn_np:[\\\\pipe\\\\httpcredentials]", L"ncacn_ip_tcp:127.0.0.1[1]",
        L"ncalrpc:[httpcredentials]"
    };
    RPC_BINDING_HANDLE Binding;
    RPC_STATUS Status;
    ULONG Before;
    unsigned i;
    int Unicode;

    for (i = 0; i < ARRAYSIZE(Bindings); i++)
    {
        for (Unicode = 0; Unicode < 2; Unicode++)
        {
            Status = RpcBindingFromStringBindingW((RPC_WSTR)Bindings[i], &Binding);
            ok(Status == RPC_S_OK, "%ls: %ld\n", Bindings[i], Status);
            if (Status != RPC_S_OK)
                continue;
            Status = RpcBindingSetAuthInfoW(Binding, NULL, RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_AUTHN_WINNT, NULL,
                                            RPC_C_AUTHZ_NONE);
            ok(Status == RPC_S_OK, "%ls: authentication %ld\n", Bindings[i], Status);
            Before = Level(Binding);

            Status = SetCredentials(Binding, Unicode, FALSE);
            ok(Status == RPC_S_INVALID_ARG, "%ls, %s, no scheme: %ld\n", Bindings[i], Unicode ? "Unicode" : "ANSI", Status);
            ok(Level(Binding) == Before, "%ls: level %lu, before the refused call %lu\n", Bindings[i], Level(Binding), Before);

            if (i == 0)
            {
                Status = SetCredentials(Binding, Unicode, TRUE);
                ok(Status == RPC_S_OK, "%ls, %s: %ld\n", Bindings[i], Unicode ? "Unicode" : "ANSI", Status);
                ok(Level(Binding) == RPC_C_AUTHN_LEVEL_CONNECT, "%ls: level %lu\n", Bindings[i], Level(Binding));
            }
            else if (is_reactos())
            {
                Status = SetCredentials(Binding, Unicode, TRUE);
                ok(Status == RPC_S_INVALID_ARG, "%ls, %s: %ld\n", Bindings[i], Unicode ? "Unicode" : "ANSI", Status);
                ok(Level(Binding) == Before, "%ls: level %lu, before the refused call %lu\n", Bindings[i], Level(Binding), Before);
            }
            RpcBindingFree(&Binding);
        }
    }
}
