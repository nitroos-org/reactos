/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     NtQueryObject(ObjectNameInformation) of an object whose full name does not fit a UNICODE_STRING
 */

#include "precomp.h"

/*
 * Measured on Windows 10 22H2 with CreateEventW: names of 100 and 32000 characters give a handle and error 0, and the
 * name query returns the full name; names of 32765 characters and more (up to 70000) also give a handle and error 0,
 * but the name query fails with STATUS_NAME_TOO_LONG.
 */
START_TEST(NtQueryObjectLongName)
{
    static const ULONG Lengths[] = { 100, 32000, 32765, 32766, 32767, 32768, 40000, 65535, 65536, 70000 };
    const ULONG BufferSize = 0x30000;
    POBJECT_NAME_INFORMATION Info;
    PWCHAR Name;
    WCHAR Prefix[32];
    ULONG i, n, PrefixLength, ReturnLength;
    NTSTATUS Status;
    HANDLE Event;
    DWORD Error;

    Name = HeapAlloc(GetProcessHeap(), 0, (70000 + 1) * sizeof(WCHAR));
    Info = HeapAlloc(GetProcessHeap(), 0, BufferSize);
    if (!Name || !Info)
    {
        skip("no memory\n");
        return;
    }

    PrefixLength = _snwprintf(Prefix, _countof(Prefix), L"QueryLongName%lu_", GetCurrentProcessId());

    for (i = 0; i < _countof(Lengths); i++)
    {
        wcscpy(Name, Prefix);
        for (n = PrefixLength; n < Lengths[i]; n++)
            Name[n] = L'a' + (WCHAR)(n % 26);
        Name[Lengths[i]] = UNICODE_NULL;

        SetLastError(0xdeadbeef);
        Event = CreateEventW(NULL, TRUE, FALSE, Name);
        Error = GetLastError();
        ok(Event != NULL, "%lu chars: CreateEventW failed, error %lu\n", Lengths[i], Error);
        if (!Event)
            continue;
        ok(Error == ERROR_SUCCESS, "%lu chars: error %lu\n", Lengths[i], Error);

        ReturnLength = 0x55555555;
        RtlFillMemory(Info, sizeof(*Info), 0x55);
        Status = NtQueryObject(Event, ObjectNameInformation, Info, BufferSize, &ReturnLength);
        if (Lengths[i] <= 32000)
        {
            ok_ntstatus(Status, STATUS_SUCCESS);
            if (NT_SUCCESS(Status))
            {
                ok(Info->Name.Length >= Lengths[i] * sizeof(WCHAR),
                   "%lu chars: name length %u\n", Lengths[i], Info->Name.Length);
                ok(Info->Name.Length == wcslen(Info->Name.Buffer) * sizeof(WCHAR),
                   "%lu chars: name length %u, the string has %Iu chars\n", Lengths[i], Info->Name.Length,
                   wcslen(Info->Name.Buffer));
                ok(Info->Name.Length >= Lengths[i] * sizeof(WCHAR) &&
                   !wcscmp(Info->Name.Buffer + Info->Name.Length / sizeof(WCHAR) - Lengths[i], Name),
                   "%lu chars: the name does not end with the name given\n", Lengths[i]);
                ok(ReturnLength >= sizeof(*Info) + Info->Name.Length,
                   "%lu chars: return length %lu\n", Lengths[i], ReturnLength);
            }
        }
        else
        {
            /* the length of the full name cannot be reported: the query fails, no wrapped length is returned */
            ok(Status == STATUS_NAME_TOO_LONG, "%lu chars: status 0x%lx (name length %u)\n", Lengths[i], Status,
               NT_SUCCESS(Status) ? Info->Name.Length : 0);
        }

        CloseHandle(Event);
    }

    HeapFree(GetProcessHeap(), 0, Info);
    HeapFree(GetProcessHeap(), 0, Name);
}
