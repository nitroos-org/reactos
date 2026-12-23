/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     RpcBindingInqAuthInfoEx of bindings of ncalrpc and ncacn_np: the level, the service and the QOS a
 *              binding reports after RpcBindingSetAuthInfo(Ex)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values are those of Windows 10.0.19045 (x64 and x86), NTLM with the caller's own credentials, QOS
 * version 1 with static tracking: the inquiry succeeds and gives the impersonation type that was set (also for a
 * binding set without a QOS: impersonate); the service is NTLM also when the default service was set; ncacn_np gives
 * the level that was set, ncalrpc packet privacy at every level; a binding that was never set has no authentication
 * (RPC_S_BINDING_HAS_NO_AUTH). No server is needed: nothing is called.
 */

#include <apitest.h>

#include <windows.h>
#include <rpc.h>

#define NOT_SET 0xFFFFFFFFu

static RPC_BINDING_HANDLE NewBinding(PCWSTR Protseq)
{
    RPC_WSTR String = NULL;
    RPC_BINDING_HANDLE Binding = NULL;
    BOOL Local = !wcscmp(Protseq, L"ncalrpc");

    if (RpcStringBindingComposeW(NULL, (RPC_WSTR)Protseq, NULL, (RPC_WSTR)(Local ? L"inqauthep" : L"\\pipe\\inqauthep"),
                                 NULL, &String) != RPC_S_OK)
        return NULL;
    if (RpcBindingFromStringBindingW(String, &Binding) != RPC_S_OK)
        Binding = NULL;
    RpcStringFreeW(&String);
    return Binding;
}

/* sets LEVEL and SERVICE with a QOS of IMP (0: RpcBindingSetAuthInfo, no QOS), then checks the inquiry */
static void CheckRow(PCWSTR Protseq, ULONG Level, ULONG Service, ULONG Imp, ULONG WantLevel, ULONG WantImp)
{
    RPC_BINDING_HANDLE Binding = NewBinding(Protseq);
    RPC_SECURITY_QOS Qos;
    ULONG GotLevel = NOT_SET, GotService = NOT_SET, GotAuthz = NOT_SET;
    RPC_AUTH_IDENTITY_HANDLE Identity = NULL;
    RPC_STATUS Status;

    ok(Binding != NULL, "%ls: no binding\n", Protseq);
    if (!Binding)
        return;
    memset(&Qos, 0, sizeof(Qos));
    Qos.Version = RPC_C_SECURITY_QOS_VERSION;
    Qos.Capabilities = RPC_C_QOS_CAPABILITIES_DEFAULT;
    Qos.IdentityTracking = RPC_C_QOS_IDENTITY_STATIC;
    Qos.ImpersonationType = Imp;
    if (Imp)
        Status = RpcBindingSetAuthInfoExW(Binding, NULL, Level, Service, NULL, RPC_C_AUTHZ_NONE, &Qos);
    else
        Status = RpcBindingSetAuthInfoW(Binding, NULL, Level, Service, NULL, RPC_C_AUTHZ_NONE);
    ok(Status == RPC_S_OK, "%ls level %lu service 0x%lx: set %ld\n", Protseq, Level, Service, Status);

    memset(&Qos, 0xcc, sizeof(Qos));
    Qos.Version = RPC_C_SECURITY_QOS_VERSION;
    Status = RpcBindingInqAuthInfoExW(Binding, NULL, &GotLevel, &GotService, &Identity, &GotAuthz,
                                      RPC_C_SECURITY_QOS_VERSION, &Qos);
    ok(Status == RPC_S_OK, "%ls level %lu imp %lu: inquiry %ld\n", Protseq, Level, Imp, Status);
    ok(GotLevel == WantLevel, "%ls level %lu imp %lu: level %lu, expected %lu\n", Protseq, Level, Imp, GotLevel,
       WantLevel);
    ok(GotService == RPC_C_AUTHN_WINNT, "%ls level %lu imp %lu: service 0x%lx\n", Protseq, Level, Imp, GotService);
    ok(Status == RPC_S_OK && Qos.ImpersonationType == WantImp, "%ls level %lu imp %lu: impersonation type %lu, "
       "expected %lu\n", Protseq, Level, Imp, Qos.ImpersonationType, WantImp);
    if (Imp)
        trace("%ls level %lu imp %lu: capabilities 0x%lx, tracking %lu (not measured)\n", Protseq, Level, Imp,
              Qos.Capabilities, Qos.IdentityTracking);

    /* the ANSI function gives the same */
    GotLevel = NOT_SET;
    memset(&Qos, 0xcc, sizeof(Qos));
    Qos.Version = RPC_C_SECURITY_QOS_VERSION;
    Status = RpcBindingInqAuthInfoExA(Binding, NULL, &GotLevel, NULL, NULL, NULL, RPC_C_SECURITY_QOS_VERSION, &Qos);
    ok(Status == RPC_S_OK && GotLevel == WantLevel && Qos.ImpersonationType == WantImp,
       "%ls level %lu imp %lu: ANSI inquiry %ld, level %lu, impersonation type %lu\n", Protseq, Level, Imp, Status,
       GotLevel, Qos.ImpersonationType);
    RpcBindingFree(&Binding);
}

START_TEST(InqAuthInfoRows)
{
    static const ULONG Levels[] = { RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_LEVEL_PKT, RPC_C_AUTHN_LEVEL_PKT_INTEGRITY,
                                    RPC_C_AUTHN_LEVEL_PKT_PRIVACY };
    RPC_BINDING_HANDLE Binding;
    RPC_SECURITY_QOS Qos;
    ULONG Level = NOT_SET;
    RPC_STATUS Status;
    int i;

    for (i = 0; i < 4; i++)
    {
        CheckRow(L"ncacn_np", Levels[i], RPC_C_AUTHN_WINNT, RPC_C_IMP_LEVEL_IMPERSONATE, Levels[i],
                 RPC_C_IMP_LEVEL_IMPERSONATE);
        CheckRow(L"ncalrpc", Levels[i], RPC_C_AUTHN_WINNT, RPC_C_IMP_LEVEL_IMPERSONATE, RPC_C_AUTHN_LEVEL_PKT_PRIVACY,
                 RPC_C_IMP_LEVEL_IMPERSONATE);
    }
    /* the default service is NTLM */
    CheckRow(L"ncacn_np", RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE,
             RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_IMP_LEVEL_IMPERSONATE);
    CheckRow(L"ncalrpc", RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE,
             RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_IMP_LEVEL_IMPERSONATE);
    /* the QOS identify is given back */
    CheckRow(L"ncalrpc", RPC_C_AUTHN_LEVEL_CONNECT, RPC_C_AUTHN_WINNT, RPC_C_IMP_LEVEL_IDENTIFY,
             RPC_C_AUTHN_LEVEL_PKT_PRIVACY, RPC_C_IMP_LEVEL_IDENTIFY);
    /* without a QOS: impersonate */
    CheckRow(L"ncacn_np", RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_AUTHN_WINNT, 0, RPC_C_AUTHN_LEVEL_CONNECT,
             RPC_C_IMP_LEVEL_IMPERSONATE);
    CheckRow(L"ncalrpc", RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_AUTHN_WINNT, 0, RPC_C_AUTHN_LEVEL_PKT_PRIVACY,
             RPC_C_IMP_LEVEL_IMPERSONATE);

    /* a binding that was never set */
    Binding = NewBinding(L"ncalrpc");
    if (Binding)
    {
        memset(&Qos, 0, sizeof(Qos));
        Status = RpcBindingInqAuthInfoExW(Binding, NULL, &Level, NULL, NULL, NULL, RPC_C_SECURITY_QOS_VERSION, &Qos);
        ok(Status == RPC_S_BINDING_HAS_NO_AUTH, "never set: inquiry %ld\n", Status);
        RpcBindingFree(&Binding);
    }
}
