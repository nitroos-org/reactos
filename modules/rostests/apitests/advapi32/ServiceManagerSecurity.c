/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SetServiceObjectSecurity on a handle of the service control manager
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows Server 2022 (build 20348): the descriptor that the manager has can be set back through a
 * handle that has WRITE_DAC (success); a handle that has only SC_MANAGER_CONNECT gets ERROR_ACCESS_DENIED.
 * The descriptor that is set is the one the manager uses afterwards: a new entry is read back, and the entry is
 * taken away again at the end.
 */

#include "precomp.h"
#include <sddl.h>

static const WCHAR ExtraSid[] = L"S-1-5-21-1111111111-2222222222-3333333333-4343";

static PSECURITY_DESCRIPTOR QuerySd(SC_HANDLE hManager)
{
    DWORD Needed = 0;
    PSECURITY_DESCRIPTOR Sd;

    QueryServiceObjectSecurity(hManager, DACL_SECURITY_INFORMATION, NULL, 0, &Needed);
    if (Needed == 0)
        return NULL;
    Sd = HeapAlloc(GetProcessHeap(), 0, Needed);
    if (Sd && !QueryServiceObjectSecurity(hManager, DACL_SECURITY_INFORMATION, Sd, Needed, &Needed))
    {
        HeapFree(GetProcessHeap(), 0, Sd);
        return NULL;
    }
    return Sd;
}

static DWORD AceCount(PSECURITY_DESCRIPTOR Sd)
{
    PACL Dacl = NULL;
    BOOL Present, Defaulted;

    if (!GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
        return 0;
    return Dacl->AceCount;
}

/* The DACL of Sd and one more entry (connect) for the SID: a new absolute descriptor in Out */
static BOOL AddEntry(PSECURITY_DESCRIPTOR Sd, PSID Sid, SECURITY_DESCRIPTOR *Out, PACL *NewAcl)
{
    PACL Dacl = NULL;
    BOOL Present, Defaulted;
    DWORD Size, i;

    if (!GetSecurityDescriptorDacl(Sd, &Present, &Dacl, &Defaulted) || !Present || !Dacl)
        return FALSE;
    Size = Dacl->AclSize + sizeof(ACCESS_ALLOWED_ACE) + GetLengthSid(Sid);
    *NewAcl = HeapAlloc(GetProcessHeap(), 0, Size);
    if (!*NewAcl || !InitializeAcl(*NewAcl, Size, ACL_REVISION))
        return FALSE;
    for (i = 0; i < Dacl->AceCount; i++)
    {
        PVOID Ace;

        if (!GetAce(Dacl, i, &Ace) || !AddAce(*NewAcl, ACL_REVISION, MAXDWORD, Ace, ((PACE_HEADER)Ace)->AceSize))
            return FALSE;
    }
    if (!AddAccessAllowedAce(*NewAcl, ACL_REVISION, SC_MANAGER_CONNECT, Sid))
        return FALSE;
    return InitializeSecurityDescriptor(Out, SECURITY_DESCRIPTOR_REVISION) &&
           SetSecurityDescriptorDacl(Out, TRUE, *NewAcl, FALSE);
}

START_TEST(ServiceManagerSecurity)
{
    SC_HANDLE hManager, hConnect;
    PSECURITY_DESCRIPTOR Original, Changed;
    SECURITY_DESCRIPTOR Sd;
    PSID Sid = NULL;
    PACL NewAcl = NULL;
    DWORD Count;
    BOOL Ret;
    HANDLE hToken = NULL, hRestricted = NULL, hImpersonation = NULL;

    hManager = OpenSCManagerW(NULL, NULL, READ_CONTROL | WRITE_DAC | SC_MANAGER_CONNECT);
    if (!hManager)
    {
        skip("OpenSCManager with WRITE_DAC: %lu\n", GetLastError());
        return;
    }

    Original = QuerySd(hManager);
    ok(Original != NULL, "QueryServiceObjectSecurity: %lu\n", GetLastError());
    if (!Original)
    {
        CloseServiceHandle(hManager);
        return;
    }
    Count = AceCount(Original);

    /* a handle that can connect only is refused */
    hConnect = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
    ok(hConnect != NULL, "OpenSCManager: %lu\n", GetLastError());
    if (hConnect)
    {
        SetLastError(0xdeadbeef);
        Ret = SetServiceObjectSecurity(hConnect, DACL_SECURITY_INFORMATION, Original);
        ok(!Ret, "SetServiceObjectSecurity succeeded with a connect-only handle\n");
        ok(GetLastError() == ERROR_ACCESS_DENIED, "error %lu, expected %u\n", GetLastError(), ERROR_ACCESS_DENIED);
        CloseServiceHandle(hConnect);
    }

    /* the descriptor it has, set back */
    SetLastError(0xdeadbeef);
    Ret = SetServiceObjectSecurity(hManager, DACL_SECURITY_INFORMATION, Original);
    ok(Ret, "SetServiceObjectSecurity of the same DACL failed: %lu\n", GetLastError());

    /* a new entry is the descriptor of the manager afterwards, and is taken away again */
    if (ConvertStringSidToSidW(ExtraSid, &Sid) && AddEntry(Original, Sid, &Sd, &NewAcl))
    {
        Ret = SetServiceObjectSecurity(hManager, DACL_SECURITY_INFORMATION, &Sd);
        ok(Ret, "SetServiceObjectSecurity of a DACL with one more entry failed: %lu\n", GetLastError());
        if (Ret)
        {
            Changed = QuerySd(hManager);
            ok(Changed != NULL && AceCount(Changed) == Count + 1, "entries now %lu, expected %lu\n",
               Changed ? AceCount(Changed) : 0, Count + 1);
            if (Changed)
                HeapFree(GetProcessHeap(), 0, Changed);

            Ret = SetServiceObjectSecurity(hManager, DACL_SECURITY_INFORMATION, Original);
            ok(Ret, "SetServiceObjectSecurity of the first DACL again failed: %lu\n", GetLastError());
            Changed = QuerySd(hManager);
            ok(Changed != NULL && AceCount(Changed) == Count, "entries after restore %lu, expected %lu\n",
               Changed ? AceCount(Changed) : 0, Count);
            if (Changed)
                HeapFree(GetProcessHeap(), 0, Changed);
        }
    }
    else
    {
        skip("no descriptor with one more entry: %lu\n", GetLastError());
    }
    CloseServiceHandle(hManager);

    /* an ordinary token (the administrator without privileges, the Administrators group denied) has no WRITE_DAC */
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &hToken))
    {
        BYTE AdminSid[SECURITY_MAX_SID_SIZE];
        DWORD Size = sizeof(AdminSid);
        SID_AND_ATTRIBUTES Disable;

        CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, AdminSid, &Size);
        Disable.Sid = AdminSid;
        Disable.Attributes = 0;
        if (CreateRestrictedToken(hToken, DISABLE_MAX_PRIVILEGE, 1, &Disable, 0, NULL, 0, NULL, &hRestricted) &&
            DuplicateTokenEx(hRestricted, TOKEN_ALL_ACCESS, NULL, SecurityImpersonation, TokenImpersonation,
                             &hImpersonation) &&
            SetThreadToken(NULL, hImpersonation))
        {
            SetLastError(0xdeadbeef);
            hManager = OpenSCManagerW(NULL, NULL, WRITE_DAC);
            ok(hManager == NULL, "an ordinary token opened the manager with WRITE_DAC\n");
            ok(GetLastError() == ERROR_ACCESS_DENIED, "error %lu, expected %u\n", GetLastError(),
               ERROR_ACCESS_DENIED);
            if (hManager)
                CloseServiceHandle(hManager);

            hConnect = OpenSCManagerW(NULL, NULL, SC_MANAGER_CONNECT);
            ok(hConnect != NULL, "OpenSCManager with an ordinary token: %lu\n", GetLastError());
            if (hConnect)
            {
                SetLastError(0xdeadbeef);
                Ret = SetServiceObjectSecurity(hConnect, DACL_SECURITY_INFORMATION, Original);
                ok(!Ret, "an ordinary token set the DACL of the manager\n");
                ok(GetLastError() == ERROR_ACCESS_DENIED, "error %lu, expected %u\n", GetLastError(),
                   ERROR_ACCESS_DENIED);
                CloseServiceHandle(hConnect);
            }
            SetThreadToken(NULL, NULL);
        }
        else
        {
            skip("no ordinary token: %lu\n", GetLastError());
        }
    }

    if (hImpersonation) CloseHandle(hImpersonation);
    if (hRestricted) CloseHandle(hRestricted);
    if (hToken) CloseHandle(hToken);
    if (NewAcl) HeapFree(GetProcessHeap(), 0, NewAcl);
    if (Sid) LocalFree(Sid);
    HeapFree(GetProcessHeap(), 0, Original);
}
