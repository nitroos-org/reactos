/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for AuditQuerySystemPolicy, AuditComputeEffectivePolicyBySid,
 *              AuditEnumeratePerUserPolicy and AuditQueryGlobalSaclW
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 as an administrator. The audit policy of a system is not the same everywhere, so a
 * call with valid arguments is only checked for its two possible answers: the policy on Windows, ERROR_NOT_SUPPORTED
 * (or ERROR_ACCESS_DENIED without the right) where there is no policy store. The calls with bad arguments have
 * one answer. The same executable runs on Windows and on ReactOS.
 */

#include "precomp.h"

typedef struct { GUID SubCategoryGuid; ULONG AuditingInformation; GUID CategoryGuid; } K_POLICY;
typedef BOOLEAN (WINAPI *FN_QUERYSYS)(const GUID *, ULONG, K_POLICY **);
typedef BOOLEAN (WINAPI *FN_EFFECTIVE)(PSID, const GUID *, ULONG, K_POLICY **);
typedef BOOLEAN (WINAPI *FN_PERUSER)(PVOID *);
typedef BOOLEAN (WINAPI *FN_GLOBALSACL)(PCWSTR, PACL *);
typedef BOOLEAN (WINAPI *FN_ENUMSUB)(const GUID *, BOOLEAN, GUID **, ULONG *);
typedef VOID (WINAPI *FN_FREE)(PVOID);

#define PENDING 0xdeadf00d

static BOOLEAN RaisesNullRef(FN_QUERYSYS pQuery, FN_EFFECTIVE pEffective, PSID Sid, const GUID *Guid)
{
    DWORD Code = 0;
    K_POLICY *Policy = NULL;

    _SEH2_TRY
    {
        if (pQuery)
            pQuery(NULL, 1, &Policy);
        else
            pEffective(Sid, NULL, 1, &Policy);
    }
    _SEH2_EXCEPT(Code = _SEH2_GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER)
    {
    }
    _SEH2_END;

    return Code == RPC_X_NULL_REF_POINTER;
}

START_TEST(AuditPolicyQuery)
{
    HMODULE hAdvapi32 = GetModuleHandleW(L"advapi32.dll");
    FN_QUERYSYS pQuery = (FN_QUERYSYS)GetProcAddress(hAdvapi32, "AuditQuerySystemPolicy");
    FN_EFFECTIVE pEffective = (FN_EFFECTIVE)GetProcAddress(hAdvapi32, "AuditComputeEffectivePolicyBySid");
    FN_PERUSER pPerUser = (FN_PERUSER)GetProcAddress(hAdvapi32, "AuditEnumeratePerUserPolicy");
    FN_GLOBALSACL pGlobalSacl = (FN_GLOBALSACL)GetProcAddress(hAdvapi32, "AuditQueryGlobalSaclW");
    FN_ENUMSUB pEnumSub = (FN_ENUMSUB)GetProcAddress(hAdvapi32, "AuditEnumerateSubCategories");
    FN_FREE pFree = (FN_FREE)GetProcAddress(hAdvapi32, "AuditFree");
    static const GUID Unknown = { 0x12345678, 0x1234, 0x1234, { 1, 2, 3, 4, 5, 6, 7, 8 } };
    SID_IDENTIFIER_AUTHORITY NtAuthority = { SECURITY_NT_AUTHORITY };
    GUID *SubGuids = NULL;
    ULONG SubCount = 0;
    K_POLICY *Policy;
    PSID System = NULL;
    BOOLEAN Ret;
    DWORD Error;

    if (!pQuery || !pEffective || !pPerUser || !pGlobalSacl || !pEnumSub || !pFree)
    {
        skip("The audit policy queries are not available\n");
        return;
    }

    Ret = pEnumSub(NULL, TRUE, &SubGuids, &SubCount);
    ok(Ret && SubCount > 0, "AuditEnumerateSubCategories failed\n");
    if (!Ret || SubCount == 0)
        return;
    ok(AllocateAndInitializeSid(&NtAuthority, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &System), "SID\n");

    /* AuditQuerySystemPolicy */
    SetLastError(PENDING);
    Policy = (K_POLICY *)(ULONG_PTR)0x77;
    Ret = pQuery(&SubGuids[0], 0, &Policy);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "Count 0: %d, %lu\n", Ret, GetLastError());
    SetLastError(PENDING);
    Ret = pQuery(&SubGuids[0], 1, NULL);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "NULL result: %d, %lu\n", Ret, GetLastError());
    SetLastError(PENDING);
    Ret = pQuery(&Unknown, 1, &Policy);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "Unknown subcategory: %d, %lu\n", Ret, GetLastError());
    ok(RaisesNullRef(pQuery, NULL, NULL, NULL), "NULL GUID array did not raise 0x6F4\n");
    SetLastError(PENDING);
    Policy = NULL;
    Ret = pQuery(&SubGuids[0], 1, &Policy);
    Error = GetLastError();
    if (Ret)
    {
        ok(Policy != NULL, "Valid subcategory: no result\n");
        if (Policy)
            ok(IsEqualGUID(&Policy->SubCategoryGuid, &SubGuids[0]), "Valid subcategory: wrong GUID\n");
        pFree(Policy);
    }
    else
    {
        ok(Error == ERROR_NOT_SUPPORTED || Error == ERROR_ACCESS_DENIED, "Valid subcategory: error %lu\n", Error);
    }

    /* AuditComputeEffectivePolicyBySid */
    SetLastError(PENDING);
    Ret = pEffective(NULL, &SubGuids[0], 1, &Policy);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "NULL SID: %d, %lu\n", Ret, GetLastError());
    SetLastError(PENDING);
    Ret = pEffective(System, &SubGuids[0], 0, &Policy);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "Effective, count 0: %d, %lu\n", Ret, GetLastError());
    SetLastError(PENDING);
    Ret = pEffective(System, &Unknown, 1, &Policy);
    ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "Effective, unknown subcategory: %d, %lu\n", Ret, GetLastError());
    {
        BYTE Bad[16] = { 9, 1, 0, 0, 0, 0, 0, 5, 18, 0, 0, 0 }; /* revision 9 */

        SetLastError(PENDING);
        Ret = pEffective((PSID)Bad, &SubGuids[0], 1, &Policy);
        ok(!Ret && GetLastError() == ERROR_INVALID_SID, "Invalid SID: %d, %lu\n", Ret, GetLastError());
    }
    ok(RaisesNullRef(NULL, pEffective, System, NULL), "Effective, NULL GUID array did not raise 0x6F4\n");
    SetLastError(PENDING);
    Policy = (K_POLICY *)(ULONG_PTR)0x77;
    Ret = pEffective(System, &SubGuids[0], 1, &Policy);
    ok(!Ret && GetLastError() == ERROR_NOT_SUPPORTED, "Valid effective: %d, %lu\n", Ret, GetLastError());
    ok(Policy == (K_POLICY *)(ULONG_PTR)0x77, "Valid effective: result written\n");

    /* AuditEnumeratePerUserPolicy */
    {
        struct { ULONG UsersCount; PSID *UserSidArray; } *Array = NULL;

        SetLastError(PENDING);
        Ret = pPerUser((PVOID *)&Array);
        ok(Ret && GetLastError() == ERROR_SUCCESS, "Per-user: %d, %lu\n", Ret, GetLastError());
        ok(Array != NULL, "Per-user: no result\n");
        if (Array)
        {
            /* a system that has no per-user policy gives an empty array */
            if (Array->UsersCount == 0)
                ok(Array->UserSidArray == NULL, "Per-user: empty array with a list\n");
            pFree(Array);
        }
    }

    /* AuditQueryGlobalSaclW */
    {
        PACL Acl;
        static const PCWSTR Names[] = { L"File", L"Key", L"file", L"Unknown" };
        ULONG i;

        for (i = 0; i < ARRAYSIZE(Names); i++)
        {
            Acl = (PACL)(ULONG_PTR)0x77;
            SetLastError(PENDING);
            Ret = pGlobalSacl(Names[i], &Acl);
            if (!Ret)
            {
                ok(GetLastError() == ERROR_FILE_NOT_FOUND, "Global SACL %ls: error %lu\n", Names[i], GetLastError());
                ok(Acl == NULL, "Global SACL %ls: result %p\n", Names[i], Acl);
            }
            else
            {
                pFree(Acl);
            }
        }
        SetLastError(PENDING);
        Ret = pGlobalSacl(L"", &Acl);
        ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "Global SACL empty name: %d, %lu\n", Ret, GetLastError());
        SetLastError(PENDING);
        Ret = pGlobalSacl(NULL, &Acl);
        ok(!Ret && GetLastError() == ERROR_INVALID_PARAMETER, "Global SACL NULL name: %d, %lu\n", Ret, GetLastError());
    }

    if (System)
        FreeSid(System);
    pFree(SubGuids);
}
