/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for the device of the emergency management console: who may open it
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The device exists only when emergency management is on (boot option /redirect=com2); elsewhere the test is skipped.
 */

#include "precomp.h"

static const ACCESS_MASK Accesses[] =
{
    GENERIC_READ | SYNCHRONIZE, GENERIC_WRITE, GENERIC_EXECUTE, FILE_READ_ATTRIBUTES, READ_CONTROL, SYNCHRONIZE
};

static NTSTATUS OpenSac(ACCESS_MASK Access)
{
    UNICODE_STRING Name = RTL_CONSTANT_STRING(L"\\Device\\SAC");
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle;
    NTSTATUS Status;

    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, Access, &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
    if (NT_SUCCESS(Status))
        NtClose(Handle);
    return Status;
}

START_TEST(SacDevice)
{
    BYTE Admins[SECURITY_MAX_SID_SIZE];
    DWORD Size = sizeof(Admins);
    SID_AND_ATTRIBUTES Disable = { Admins, 0 };
    HANDLE Self, Restricted = NULL, Token = NULL;
    NTSTATUS Status, Refused[RTL_NUMBER_OF(Accesses)];
    ULONG i;
    BOOL Ret;

    Status = OpenSac(FILE_READ_DATA);
    if (Status == STATUS_OBJECT_NAME_NOT_FOUND)
    {
        skip("Emergency management is off\n");
        return;
    }

    /* The driver does not implement the open: it fails, and the request ends */
    for (i = 0; i < 100; i++)
    {
        Status = OpenSac(Accesses[i % RTL_NUMBER_OF(Accesses)]);
        ok(Status == STATUS_NOT_IMPLEMENTED, "Open %lu: 0x%lx\n", i, Status);
    }

    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Admins, &Size);
    Ret = OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Self);
    ok(Ret, "OpenProcessToken failed: %lu\n", GetLastError());
    if (!Ret)
        return;
    if (CreateRestrictedToken(Self, DISABLE_MAX_PRIVILEGE, 1, &Disable, 0, NULL, 0, NULL, &Restricted))
    {
        DuplicateTokenEx(Restricted, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityImpersonation, TokenImpersonation, &Token);
        CloseHandle(Restricted);
    }
    CloseHandle(Self);
    ok(Token != NULL, "No token of a standard user: %lu\n", GetLastError());
    if (!Token)
        return;

    Ret = ImpersonateLoggedOnUser(Token);
    ok(Ret, "ImpersonateLoggedOnUser failed: %lu\n", GetLastError());
    if (Ret)
    {
        for (i = 0; i < RTL_NUMBER_OF(Accesses); i++)
            Refused[i] = OpenSac(Accesses[i]);
        RevertToSelf();
        for (i = 0; i < RTL_NUMBER_OF(Accesses); i++)
            ok(Refused[i] == STATUS_ACCESS_DENIED, "Access 0x%lx: 0x%lx\n", Accesses[i], Refused[i]);
    }
    CloseHandle(Token);
}
