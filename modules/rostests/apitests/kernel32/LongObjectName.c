/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A named object whose name is longer than 32766 characters
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (rows Y14 and X42): CreateEventW with a 39990-character name succeeds with error 0; the
 * name is cut at 32766 characters (a UNICODE_STRING length holds at most 65535 bytes, 65534 for whole characters):
 * OpenEventW with the first 32766, 32767 or all 39990 characters opens the same object, with 32765 characters it
 * does not (error 2), neither does a prefix of 7222, 14444 or 100 characters (nothing wraps at 16 bits), and a second
 * CreateEventW with the full name gives ERROR_ALREADY_EXISTS.
 */

#include "precomp.h"

#define LONG_NAME_LENGTH 39990

static WCHAR *MakeName(ULONG Length)
{
    WCHAR *Name = HeapAlloc(GetProcessHeap(), 0, (Length + 1) * sizeof(WCHAR));
    ULONG i;

    if (!Name)
        return NULL;
    wcscpy(Name, L"LongObjectName_");
    for (i = 15; i < Length; i++)
        Name[i] = L'a' + (i % 26);
    Name[Length] = UNICODE_NULL;
    return Name;
}

/* Opens the first Length characters of Name; Same: the opened object is the one of Event */
static void CheckPrefix(WCHAR *Name, ULONG Length, HANDLE Event, BOOL ExpectOpen)
{
    WCHAR Saved = Name[Length];
    HANDLE Opened;
    DWORD Error;

    Name[Length] = UNICODE_NULL;
    SetLastError(0xDEADBEEF);
    Opened = OpenEventW(SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, Name);
    Error = GetLastError();
    Name[Length] = Saved;

    if (ExpectOpen)
    {
        ok(Opened != NULL, "%lu characters: OpenEventW failed, error %lu\n", Length, Error);
        if (Opened)
        {
            ResetEvent(Event);
            SetEvent(Opened);
            ok(WaitForSingleObject(Event, 0) == WAIT_OBJECT_0, "%lu characters: not the object that was created\n", Length);
            ResetEvent(Event);
            CloseHandle(Opened);
        }
    }
    else
    {
        ok(Opened == NULL, "%lu characters: OpenEventW opened an object\n", Length);
        ok(Error == ERROR_FILE_NOT_FOUND, "%lu characters: error %lu, expected 2\n", Length, Error);
        if (Opened)
            CloseHandle(Opened);
    }
}

START_TEST(LongObjectName)
{
    WCHAR *Name = MakeName(LONG_NAME_LENGTH);
    HANDLE Event, Second;
    DWORD Error;

    if (!Name)
    {
        skip("no memory\n");
        return;
    }

    SetLastError(0xDEADBEEF);
    Event = CreateEventW(NULL, TRUE, FALSE, Name);
    Error = GetLastError();
    ok(Event != NULL, "CreateEventW with %d characters failed, error %lu\n", LONG_NAME_LENGTH, Error);
    ok(Error == 0, "error %lu, expected 0\n", Error);
    if (!Event)
        return;

    CheckPrefix(Name, 32766, Event, TRUE);
    CheckPrefix(Name, 32767, Event, TRUE);
    CheckPrefix(Name, LONG_NAME_LENGTH, Event, TRUE);
    CheckPrefix(Name, 32765, Event, FALSE);
    CheckPrefix(Name, 7222, Event, FALSE);
    CheckPrefix(Name, 14444, Event, FALSE);
    CheckPrefix(Name, 100, Event, FALSE);

    SetLastError(0xDEADBEEF);
    Second = CreateEventW(NULL, TRUE, FALSE, Name);
    Error = GetLastError();
    ok(Second != NULL, "second CreateEventW failed, error %lu\n", Error);
    ok(Error == ERROR_ALREADY_EXISTS, "second CreateEventW: error %lu, expected %d\n", Error, ERROR_ALREADY_EXISTS);
    if (Second)
        CloseHandle(Second);

    CloseHandle(Event);
    HeapFree(GetProcessHeap(), 0, Name);
}
