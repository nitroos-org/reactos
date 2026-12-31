/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for who may open the keyboard and mouse class devices
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 *
 * Input is read by the system only: a standard user gets no handle to a class device, and none that can read
 * a keyboard or mouse behind it (the device interfaces). Asking such a device for its attributes stays possible.
 * Only a keyboard or mouse that is a HID collection opens for writing as well; nothing can be read with that handle.
 */

#include "precomp.h"

static WCHAR Devices[64][160];
static ULONG DeviceCount;

/* An impersonation token of a standard user, made from the test's own */
static HANDLE MakeStandardToken(void)
{
    BYTE Admins[SECURITY_MAX_SID_SIZE];
    HANDLE Self, Restricted = NULL, Token = NULL;
    SID_AND_ATTRIBUTES Disable;
    DWORD Size = sizeof(Admins);

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY | TOKEN_DUPLICATE, &Self))
        return NULL;
    CreateWellKnownSid(WinBuiltinAdministratorsSid, NULL, Admins, &Size);
    Disable.Sid = Admins;
    Disable.Attributes = 0;
    if (CreateRestrictedToken(Self, DISABLE_MAX_PRIVILEGE, 1, &Disable, 0, NULL, 0, NULL, &Restricted))
    {
        DuplicateTokenEx(Restricted, TOKEN_QUERY | TOKEN_IMPERSONATE, NULL, SecurityImpersonation,
                         TokenImpersonation, &Token);
        CloseHandle(Restricted);
    }
    CloseHandle(Self);
    return Token;
}

static BOOL IsLocalSystem(void)
{
    BYTE Buffer[256];
    HANDLE Self;
    DWORD Size;
    BOOL Ret;

    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Self))
        return FALSE;
    Ret = GetTokenInformation(Self, TokenUser, Buffer, sizeof(Buffer), &Size) &&
          IsWellKnownSid(((PTOKEN_USER)Buffer)->User.Sid, WinLocalSystemSid);
    CloseHandle(Self);
    return Ret;
}

static NTSTATUS OpenDevice(PCWSTR Name, ACCESS_MASK Access, PHANDLE Handle)
{
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    UNICODE_STRING String;

    *Handle = NULL;
    RtlInitUnicodeString(&String, Name);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, NULL, NULL);
    return NtOpenFile(Handle, Access, &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
}

/* Adds the names in an object directory that contain one of the two texts */
static void AddNames(PCWSTR Directory, PCWSTR Text1, PCWSTR Text2)
{
    UCHAR Buffer[2048];
    POBJECT_DIRECTORY_INFORMATION Entry = (POBJECT_DIRECTORY_INFORMATION)Buffer;
    OBJECT_ATTRIBUTES Attributes;
    UNICODE_STRING String;
    ULONG Context = 0, Length;
    HANDLE Handle;
    NTSTATUS Status;

    RtlInitUnicodeString(&String, Directory);
    InitializeObjectAttributes(&Attributes, &String, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenDirectoryObject(&Handle, DIRECTORY_QUERY, &Attributes);
    if (!NT_SUCCESS(Status))
    {
        trace("%ls: 0x%lx\n", Directory, Status);
        return;
    }
    while (DeviceCount < RTL_NUMBER_OF(Devices) &&
           NT_SUCCESS(NtQueryDirectoryObject(Handle, Buffer, sizeof(Buffer), TRUE, FALSE, &Context, &Length)))
    {
        if (!wcsstr(Entry->Name.Buffer, Text1) && !wcsstr(Entry->Name.Buffer, Text2))
            continue;
        _snwprintf(Devices[DeviceCount], RTL_NUMBER_OF(Devices[0]) - 1, L"%ls\\%ls", Directory, Entry->Name.Buffer);
        DeviceCount++;
    }
    NtClose(Handle);
}

START_TEST(InputClassAccess)
{
    static const ACCESS_MASK Accesses[] =
    {
        GENERIC_READ | SYNCHRONIZE, FILE_READ_DATA, GENERIC_WRITE, FILE_WRITE_DATA, GENERIC_EXECUTE,
        GENERIC_ALL, WRITE_DAC, FILE_READ_ATTRIBUTES | SYNCHRONIZE
    };
    static NTSTATUS Statuses[RTL_NUMBER_OF(Devices)][RTL_NUMBER_OF(Accesses) + 1];
    static NTSTATUS ReadStatuses[RTL_NUMBER_OF(Devices)];
    IO_STATUS_BLOCK Iosb;
    UCHAR Buffer[256];
    BOOLEAN Hid;
    ULONG i, j, ClassCount;
    WCHAR Below[180];
    HANDLE Token, Handle;
    NTSTATUS Status;
    BOOL Ret;

    AddNames(L"\\Device", L"KeyboardClass", L"PointerClass");
    ClassCount = DeviceCount;
    AddNames(L"\\GLOBAL??", L"{884b96c3-56ef-11d1-bc8c-00a0c91405dd}", L"{884B96C3-56EF-11D1-BC8C-00A0C91405DD}");
    AddNames(L"\\GLOBAL??", L"{378de44c-56ef-11d1-bc8c-00a0c91405dd}", L"{378DE44C-56EF-11D1-BC8C-00A0C91405DD}");
    if (!DeviceCount)
    {
        skip("No keyboard and no mouse\n");
        return;
    }

    /* The administrator still can, except for a HID collection: only the system reads that */
    for (i = 0; i < DeviceCount; i++)
    {
        Status = OpenDevice(Devices[i], FILE_READ_DATA | SYNCHRONIZE, &Handle);
        trace("%ls: 0x%lx\n", Devices[i], Status);
        if (i < ClassCount)
            ok(Status == STATUS_SUCCESS, "%ls: 0x%lx\n", Devices[i], Status);
        else if (wcsstr(Devices[i], L"\\HID#"))
            ok(Status == STATUS_ACCESS_DENIED, "%ls: 0x%lx\n", Devices[i], Status);
        else
            ok(Status != STATUS_ACCESS_DENIED, "%ls: 0x%lx\n", Devices[i], Status);
        if (NT_SUCCESS(Status))
            NtClose(Handle);
    }

    if (IsLocalSystem() || !(Token = MakeStandardToken()))
    {
        skip("No token of a standard user\n");
        return;
    }
    Ret = ImpersonateLoggedOnUser(Token);
    ok(Ret, "ImpersonateLoggedOnUser failed: %lu\n", GetLastError());
    if (Ret)
    {
        for (i = 0; i < DeviceCount; i++)
        {
            for (j = 0; j < RTL_NUMBER_OF(Accesses); j++)
            {
                Statuses[i][j] = OpenDevice(Devices[i], Accesses[j], &Handle);
                if (!NT_SUCCESS(Statuses[i][j]))
                    continue;
                if (Accesses[j] == GENERIC_WRITE)
                    ReadStatuses[i] = NtReadFile(Handle, NULL, NULL, NULL, &Iosb, Buffer, sizeof(Buffer), NULL, NULL);
                NtClose(Handle);
            }
            _snwprintf(Below, RTL_NUMBER_OF(Below) - 1, L"%ls\\x", Devices[i]);
            Statuses[i][j] = OpenDevice(Below, GENERIC_READ | SYNCHRONIZE, &Handle);
            if (NT_SUCCESS(Statuses[i][j]))
                NtClose(Handle);
        }
        RevertToSelf();
        for (i = 0; i < DeviceCount; i++)
        {
            Hid = i >= ClassCount && wcsstr(Devices[i], L"\\HID#");
            for (j = 0; j < RTL_NUMBER_OF(Accesses); j++)
            {
                if (Hid && (Accesses[j] == GENERIC_WRITE || Accesses[j] == FILE_WRITE_DATA))
                    ok(Statuses[i][j] == STATUS_SUCCESS, "%ls, access 0x%lx: 0x%lx\n",
                       Devices[i], Accesses[j], Statuses[i][j]);
                else if (i >= ClassCount && Accesses[j] == (FILE_READ_ATTRIBUTES | SYNCHRONIZE))
                    ok(Statuses[i][j] != STATUS_ACCESS_DENIED, "%ls, attributes: 0x%lx\n", Devices[i], Statuses[i][j]);
                else
                    ok(Statuses[i][j] == STATUS_ACCESS_DENIED, "%ls, access 0x%lx: 0x%lx\n",
                       Devices[i], Accesses[j], Statuses[i][j]);
            }
            ok(Statuses[i][j] == STATUS_ACCESS_DENIED, "%ls\\x: 0x%lx\n", Devices[i], Statuses[i][j]);
            if (Hid)
                ok(ReadStatuses[i] == STATUS_ACCESS_DENIED, "%ls, read: 0x%lx\n", Devices[i], ReadStatuses[i]);
        }
    }
    CloseHandle(Token);
}
