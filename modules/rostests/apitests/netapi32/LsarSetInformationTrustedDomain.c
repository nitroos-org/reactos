/*
 * PROJECT:     ReactOS netapi32.dll API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The information of LsarSetInformationTrustedDomain is described by the InformationClass argument
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The request is made on the handle of the policy, not of a trusted domain, so that it cannot change anything: the
 * server has to answer it with an error.
 */

#include <apitest.h>

#include <rpc.h>
#include <lsa_c.h>

handle_t __RPC_USER PLSAPR_SERVER_NAME_bind(PLSAPR_SERVER_NAME SystemName)
{
    handle_t Binding = NULL;
    WCHAR *String;

    if (RpcStringBindingComposeW(NULL, L"ncacn_np", SystemName, L"\\pipe\\lsarpc", NULL, &String) == RPC_S_OK)
    {
        RpcBindingFromStringBindingW(String, &Binding);
        RpcStringFreeW(&String);
    }
    return Binding;
}

void __RPC_USER PLSAPR_SERVER_NAME_unbind(PLSAPR_SERVER_NAME SystemName, handle_t Binding)
{
    RpcBindingFree(&Binding);
}

static void Test_Class(LSAPR_HANDLE Policy, TRUSTED_INFORMATION_CLASS Class, LSAPR_TRUSTED_DOMAIN_INFO *Info)
{
    NTSTATUS Status = 0;
    DWORD Exception = 0;

    RpcTryExcept
    {
        Status = LsarSetInformationTrustedDomain(Policy, Class, Info);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Exception = RpcExceptionCode();
    }
    RpcEndExcept;
    trace("class %d: status %08lx, exception %lu\n", Class, Status, Exception);
    ok(Exception == 0, "class %d: exception %lu\n", Class, Exception);
    ok(Exception != 0 || Status < 0, "class %d: status %08lx\n", Class, Status);
}

START_TEST(LsarSetInformationTrustedDomain)
{
    LSAPR_OBJECT_ATTRIBUTES Attributes;
    LSAPR_TRUSTED_DOMAIN_INFO Info;
    LSAPR_HANDLE Policy = NULL;
    WCHAR Name[] = L"apitest";
    NTSTATUS Status;

    memset(&Attributes, 0, sizeof(Attributes));
    Attributes.Length = sizeof(Attributes);
    RpcTryExcept
    {
        Status = LsarOpenPolicy(NULL, &Attributes, 0x0001 /* POLICY_VIEW_LOCAL_INFORMATION */, &Policy);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = RpcExceptionCode();
    }
    RpcEndExcept;
    ok(Status == 0 && Policy != NULL, "LsarOpenPolicy: %08lx\n", Status);
    if (Policy == NULL)
        return;

    memset(&Info, 0, sizeof(Info));
    Info.TrustedPosixOffsetInfo.Offset = 1;
    Test_Class(Policy, TrustedPosixOffsetInformation, &Info);

    memset(&Info, 0, sizeof(Info));
    Info.TrustedDomainNameInfo.Name.Length = Info.TrustedDomainNameInfo.Name.MaximumLength = sizeof(Name) - sizeof(WCHAR);
    Info.TrustedDomainNameInfo.Name.Buffer = Name;
    Test_Class(Policy, TrustedDomainNameInformation, &Info);

    RpcTryExcept
    {
        Status = LsarClose(&Policy);
    }
    RpcExcept(EXCEPTION_EXECUTE_HANDLER)
    {
        Status = RpcExceptionCode();
    }
    RpcEndExcept;
    ok(Status == 0, "LsarClose: %08lx\n", Status);
}
