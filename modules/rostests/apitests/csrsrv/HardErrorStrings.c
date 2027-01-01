/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The strings of a hard error arrive whole in its caption and text
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The caption and the text are read from the system event log, where every hard error is noted. ErrorMode is 2 meanwhile,
 * so that the error of a missing DLL is answered without a box. Service notifications have a box in any mode, here with a
 * timeout of a tenth of a second.
 */

#define WIN32_NO_STATUS
#include <apitest.h>
#include <ndk/ntndk.h>
#include <winuser.h>
#include <winreg.h>
#include <wchar.h>

#define LONGEST 5000

static WCHAR g_Caption[LONGEST + 300], g_Text[LONGEST + 1000], g_Plain[1000];
static WCHAR g_String[LONGEST + 1], g_Program[MAX_PATH];
static ULONGLONG g_Records[0x10000 / sizeof(ULONGLONG)];

/* The number of the newest record, 0 when the log cannot be read */
static DWORD NewestRecord(HANDLE Log)
{
    DWORD Oldest, Count;

    if (!GetOldestEventLogRecord(Log, &Oldest) || !GetNumberOfEventLogRecords(Log, &Count) || !Count)
        return 0;
    return Oldest + Count - 1;
}

/* Gets caption and text of the newest hard error after the record Before, if its caption starts with Start */
static BOOL ReadHardError(DWORD Before, PCWSTR Start)
{
    HANDLE Log = OpenEventLogW(NULL, L"System");
    DWORD Read, Needed, Offset;
    BOOL Found = FALSE, More = TRUE;
    PEVENTLOGRECORD Record;
    PCWSTR Caption, Text;

    g_Caption[0] = g_Text[0] = 0;
    if (!Log)
        return FALSE;
    while (!Found && More && ReadEventLogW(Log, EVENTLOG_BACKWARDS_READ | EVENTLOG_SEQUENTIAL_READ, 0, g_Records,
                                           sizeof(g_Records), &Read, &Needed))
    {
        for (Offset = 0; !Found && More && Offset < Read; Offset += Record->Length)
        {
            Record = (PEVENTLOGRECORD)((PBYTE)g_Records + Offset);
            Caption = (PCWSTR)((PBYTE)Record + Record->StringOffset);
            More = Record->RecordNumber > Before;
            if (!More || Record->NumStrings != 2 || wcscmp((PCWSTR)(Record + 1), L"Application Popup") ||
                _wcsnicmp(Caption, Start, wcslen(Start)))
            {
                continue;
            }
            Text = Caption + wcslen(Caption) + 1;
            lstrcpynW(g_Caption, Caption, _countof(g_Caption));
            lstrcpynW(g_Text, Text, _countof(g_Text));
            Found = TRUE;
        }
    }
    CloseEventLog(Log);
    return Found;
}

/* A string of Length characters, without a terminator in its length or its maximum length */
static void MakeString(PUNICODE_STRING String, PWSTR Buffer, UINT Length)
{
    UINT i;

    for (i = 0; i < Length; i++)
        Buffer[i] = i ? L'a' + i % 26 : L'|';      /* no message text has the first character */
    Buffer[Length] = L'#';
    String->Buffer = Buffer;
    String->Length = String->MaximumLength = (USHORT)(Length * sizeof(WCHAR));
}

static void TestMissingDll(HANDLE Log, UINT Length)
{
    UNICODE_STRING String;
    ULONG_PTR Parameter = (ULONG_PTR)&String;
    ULONG Response = 0xdead;
    NTSTATUS Status;
    PWSTR Place;
    DWORD Before = NewestRecord(Log);

    MakeString(&String, g_String, Length);
    Status = NtRaiseHardError(STATUS_DLL_NOT_FOUND, 1, 1, &Parameter, OptionOk, &Response);
    ok(Status == STATUS_SUCCESS, "Length %u: status %lx\n", Length, Status);
    ok(Response == ResponseOk, "Length %u: response %lu\n", Length, Response);
    ok(ReadHardError(Before, g_Program), "Length %u: no record of the error\n", Length);
    ok(!wcsncmp(g_Caption + wcslen(g_Program), L" - ", 3) && g_Caption[wcslen(g_Program) + 3],
       "Length %u: caption %s\n", Length, wine_dbgstr_w(g_Caption));
    ok(!wcschr(g_Text, L'#'), "Length %u: the text goes on behind the string\n", Length);

    /* Without the string the text is the one of the empty string */
    if (!Length)
    {
        lstrcpynW(g_Plain, g_Text, _countof(g_Plain));
        ok(g_Plain[0] != 0, "The text is empty\n");
        return;
    }
    g_String[Length] = 0;
    Place = wcsstr(g_Text, g_String);
    ok(Place != NULL, "Length %u: the string is not in the text %s\n", Length, wine_dbgstr_w(g_Text));
    if (Place)
    {
        memmove(Place, Place + Length, (wcslen(Place + Length) + 1) * sizeof(WCHAR));
        ok(!wcscmp(g_Text, g_Plain), "Length %u: the rest of the text is %s\n", Length, wine_dbgstr_w(g_Text));
    }
}

/* The longest string that has room for a terminator. The text with it is longer than any string, so its end is cut. */
static void TestLongest(void)
{
    static WCHAR Buffer[UNICODE_STRING_MAX_CHARS];
    UNICODE_STRING String;
    ULONG_PTR Parameter = (ULONG_PTR)&String;
    ULONG Response = 0xdead;
    NTSTATUS Status;

    MakeString(&String, Buffer, _countof(Buffer) - 1);
    Status = NtRaiseHardError(STATUS_DLL_NOT_FOUND, 1, 1, &Parameter, OptionOk, &Response);
    ok(Status == STATUS_SUCCESS, "Longest: status %lx\n", Status);
    ok(Response == ResponseOk, "Longest: response %lu\n", Response);
}

static void TestNotification(HANDLE Log, UINT TextLength, UINT CaptionLength)
{
    static WCHAR Caption[LONGEST + 1];
    UNICODE_STRING Strings[2];
    ULONG_PTR Parameters[4] = { (ULONG_PTR)&Strings[0], (ULONG_PTR)&Strings[1], MB_OK, 100 };
    ULONG Response = 0xdead;
    NTSTATUS Status;
    DWORD Before = NewestRecord(Log);

    MakeString(&Strings[0], g_String, TextLength);
    MakeString(&Strings[1], Caption, CaptionLength);
    Status = NtRaiseHardError(STATUS_SERVICE_NOTIFICATION, 4, 3, Parameters, OptionOk, &Response);
    ok(Status == STATUS_SUCCESS, "%u, %u: status %lx\n", TextLength, CaptionLength, Status);
    g_String[TextLength] = Caption[CaptionLength] = 0;
    ok(ReadHardError(Before, Caption), "%u, %u: no record of the error\n", TextLength, CaptionLength);
    ok(!wcscmp(g_Caption, Caption), "%u, %u: caption %s\n", TextLength, CaptionLength, wine_dbgstr_w(g_Caption));
    ok(!wcscmp(g_Text, g_String), "%u, %u: text %s\n", TextLength, CaptionLength, wine_dbgstr_w(g_Text));
}

START_TEST(HardErrorStrings)
{
    static const UINT Lengths[] = { 0, 1, 12, 300, 3000, LONGEST };
    WCHAR Path[MAX_PATH];
    DWORD Mode = 2, OldMode = 0, Size = sizeof(OldMode), Now = 0;
    USEROBJECTFLAGS Flags;
    UINT i, OldErrorMode;
    HANDLE Log;
    LONG Error;
    HKEY Key;

    GetModuleFileNameW(NULL, Path, _countof(Path));
    lstrcpynW(g_Program, wcsrchr(Path, L'\\') + 1, _countof(g_Program));

    if (!GetUserObjectInformationW(GetProcessWindowStation(), UOI_FLAGS, &Flags, sizeof(Flags), NULL) ||
        !(Flags.dwFlags & WSF_VISIBLE))
    {
        skip("No interactive window station\n");
        return;
    }
    Log = OpenEventLogW(NULL, L"System");
    if (!Log || !NewestRecord(Log))
    {
        skip("The system event log cannot be read: %lu\n", GetLastError());
        if (Log) CloseEventLog(Log);
        return;
    }
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Windows", 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &Key))
    {
        skip("The error mode of the system cannot be set\n");
        CloseEventLog(Log);
        return;
    }

    /* in the mode of the test program the kernel answers without the server */
    OldErrorMode = SetErrorMode(0);

    Error = RegQueryValueExW(Key, L"ErrorMode", NULL, NULL, (PBYTE)&OldMode, &Size);
    RegSetValueExW(Key, L"ErrorMode", 0, REG_DWORD, (PBYTE)&Mode, sizeof(Mode));
    Size = sizeof(Now);
    RegQueryValueExW(Key, L"ErrorMode", NULL, NULL, (PBYTE)&Now, &Size);
    if (Now == Mode)
    {
        for (i = 0; i < _countof(Lengths); i++)
            TestMissingDll(Log, Lengths[i]);
        TestLongest();
        /* the server goes on as before */
        TestMissingDll(Log, 12);
    }
    else
    {
        /* there would be a box that waits for an answer */
        skip("The error mode of the system was not set\n");
    }
    if (Error == ERROR_SUCCESS)
        RegSetValueExW(Key, L"ErrorMode", 0, REG_DWORD, (PBYTE)&OldMode, sizeof(OldMode));
    else
        RegDeleteValueW(Key, L"ErrorMode");
    RegCloseKey(Key);

    TestNotification(Log, 12, 7);
    TestNotification(Log, 0, 12);
    TestNotification(Log, 3000, 300);

    SetErrorMode(OldErrorMode);
    CloseEventLog(Log);
}
