/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the argument checks of EventAccessControl, EventAccessQuery and EventAccessRemove, and for
 *              TraceSetInformation with a handle that names no session
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 as an administrator. Nothing is changed: EventAccessControl and EventAccessRemove only
 * get arguments that are refused, and EventAccessQuery asks for a GUID that has no descriptor, which Windows answers
 * with the default one (ERROR_MORE_DATA for a NULL buffer, with the size) and ReactOS, which has no store of
 * descriptors, with ERROR_NOT_SUPPORTED. Class 6 of TraceSetInformation is 0 on Windows and ERROR_NOT_SUPPORTED
 * on ReactOS, which has no effect to report. The same executable runs on Windows and on ReactOS.
 */

#include "precomp.h"

typedef ULONG (WINAPI *FN_CONTROL)(LPGUID, ULONG, PSID, ULONG, BOOLEAN);
typedef ULONG (WINAPI *FN_QUERY)(LPGUID, PSECURITY_DESCRIPTOR, PULONG);
typedef ULONG (WINAPI *FN_REMOVE)(LPGUID);
typedef ULONG (WINAPI *FN_SETINFO)(ULONG64, ULONG, PVOID, ULONG);

START_TEST(EventAccessArgs)
{
    HMODULE hAdvapi32 = GetModuleHandleW(L"advapi32.dll");
    FN_CONTROL pControl = (FN_CONTROL)GetProcAddress(hAdvapi32, "EventAccessControl");
    FN_QUERY pQuery = (FN_QUERY)GetProcAddress(hAdvapi32, "EventAccessQuery");
    FN_REMOVE pRemove = (FN_REMOVE)GetProcAddress(hAdvapi32, "EventAccessRemove");
    FN_SETINFO pSetInfo = (FN_SETINFO)GetProcAddress(hAdvapi32, "TraceSetInformation");
    SID_IDENTIFIER_AUTHORITY NtAuthority = { SECURITY_NT_AUTHORITY };
    PSID Admins = NULL;
    GUID Guid;
    static const GUID FreshGuid = { 0x4b29a001, 0x2b6e, 0x4e7e, { 0x9a, 0x11, 0x5c, 0x0d, 0x33, 0xe7, 0x70, 0x29 } };
    ULONG Size, Ret, Handle, Class;
    BYTE Buffer[2048];
    static const ULONG64 Handles[] = { 0, 1, 2, 0x1234 };
    /* index = information class; 0xFFFF = 0 on Windows, ERROR_NOT_SUPPORTED where nothing can be set */
    static const ULONG Expected[16] = { 50, 50, 50, 1462, 4201, 0 /* class 5, below */, 0xFFFF, 50, 1462, 4201, 1462, 50, 50, 50, 50, 87 };

    if (!pControl || !pQuery || !pRemove || !pSetInfo)
    {
        skip("The event access calls are not available\n");
        return;
    }

    ok(AllocateAndInitializeSid(&NtAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &Admins), "SID\n");
    Guid = FreshGuid;

    Ret = pControl(NULL, 0, Admins, 0x80, TRUE);
    ok(Ret == ERROR_INVALID_PARAMETER, "EventAccessControl NULL GUID: %lu\n", Ret);
    Ret = pControl(&Guid, 0, NULL, 0x80, TRUE);
    ok(Ret == ERROR_INVALID_PARAMETER, "EventAccessControl NULL SID: %lu\n", Ret);
    Ret = pControl(&Guid, 9, Admins, 0x80, TRUE);
    ok(Ret == ERROR_INVALID_PARAMETER, "EventAccessControl operation 9: %lu\n", Ret);
    Ret = pRemove(NULL);
    ok(Ret == ERROR_INVALID_PARAMETER, "EventAccessRemove NULL GUID: %lu\n", Ret);

    Size = sizeof(Buffer);
    Ret = pQuery(NULL, Buffer, &Size);
    ok(Ret == ERROR_INVALID_PARAMETER, "EventAccessQuery NULL GUID: %lu\n", Ret);
    Ret = pQuery(&Guid, Buffer, NULL);
    ok(Ret == ERROR_INVALID_PARAMETER, "EventAccessQuery NULL size: %lu\n", Ret);
    Size = 0;
    Ret = pQuery(&Guid, NULL, &Size);
    ok(Ret == ERROR_MORE_DATA || Ret == ERROR_NOT_SUPPORTED, "EventAccessQuery size query: %lu\n", Ret);
    if (Ret == ERROR_MORE_DATA)
    {
        ok(Size > 0 && Size <= sizeof(Buffer), "EventAccessQuery size %lu\n", Size);
        Ret = pQuery(&Guid, Buffer, &Size);
        ok(Ret == ERROR_SUCCESS, "EventAccessQuery default descriptor: %lu\n", Ret);
        ok(IsValidSecurityDescriptor((PSECURITY_DESCRIPTOR)Buffer), "EventAccessQuery: not a valid descriptor\n");
    }

    for (Handle = 0; Handle < ARRAYSIZE(Handles); Handle++)
    {
        for (Class = 0; Class < 16; Class++)
        {
            ULONG Want = Expected[Class], Zero = 0;

            if (Class == 5)
                Want = Handles[Handle] == 0 ? 24 : 87;
            Ret = pSetInfo(Handles[Handle], Class, &Zero, sizeof(Zero));
            if (Want == 0xFFFF)
                ok(Ret == 0 || Ret == ERROR_NOT_SUPPORTED, "Handle 0x%I64x class %lu: %lu\n", Handles[Handle], Class, Ret);
            else
                ok(Ret == Want, "Handle 0x%I64x class %lu: %lu, expected %lu\n", Handles[Handle], Class, Ret, Want);
        }
    }
    Ret = pSetInfo(0x1234, 1, NULL, 4);
    ok(Ret == ERROR_NOT_SUPPORTED, "Class 1 with a NULL buffer: %lu\n", Ret);
    Ret = pSetInfo(0x1234, 1, Buffer, 0);
    ok(Ret == ERROR_NOT_SUPPORTED, "Class 1 with length 0: %lu\n", Ret);

    if (Admins)
        FreeSid(Admins);
}
