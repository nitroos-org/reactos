/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The process of the RestrictedWorkerToken test: links no user32, as the package deployment worker
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Command line: the program name, an inherited file handle and an inherited pipe handle (hex), the path of a
 * file only its owner may read and the path of a medium-integrity file (both quoted).
 */

#include <windows.h>
#include "restrictedworker.h"

static ULONG_PTR ParseHandle(PCWSTR *Text)
{
    ULONG_PTR Value = 0;
    PCWSTR p = *Text;

    while (*p == L' ') p++;
    for (;; p++)
    {
        if (*p >= L'0' && *p <= L'9') Value = (Value << 4) | (*p - L'0');
        else if (*p >= L'a' && *p <= L'f') Value = (Value << 4) | (*p - L'a' + 10);
        else if (*p >= L'A' && *p <= L'F') Value = (Value << 4) | (*p - L'A' + 10);
        else break;
    }
    *Text = p;
    return Value;
}

static PCWSTR NextQuoted(PCWSTR *Text, PWSTR Out, DWORD Count)
{
    PCWSTR p = *Text;
    DWORD i = 0;

    while (*p == L' ') p++;
    if (*p == L'"')
    {
        p++;
        while (*p && *p != L'"' && i + 1 < Count) Out[i++] = *p++;
        if (*p == L'"') p++;
    }
    Out[i] = 0;
    *Text = p;
    return Out;
}

static DWORD OpenError(PCWSTR Path, DWORD Access)
{
    HANDLE File = CreateFileW(Path, Access, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);

    if (File == INVALID_HANDLE_VALUE)
        return GetLastError();
    CloseHandle(File);
    return 0;
}

int main(void)
{
    PCWSTR Text = GetCommandLineW();
    WCHAR Unreadable[MAX_PATH], Medium[MAX_PATH], Command[MAX_PATH + 32];
    WORKER_REPORT Report = { 0 };
    BYTE Buffer[1024];
    STARTUPINFOW Si = { sizeof(Si) };
    PROCESS_INFORMATION Pi;
    HANDLE Input, Pipe, Token;
    DWORD Length, Written, i;
    static const char Expected[] = WORKER_TEXT;

    /* skip the program name */
    if (*Text == L'"')
    {
        Text++;
        while (*Text && *Text != L'"') Text++;
        if (*Text) Text++;
    }
    else
        while (*Text && *Text != L' ') Text++;
    Input = (HANDLE)ParseHandle(&Text);
    Pipe = (HANDLE)ParseHandle(&Text);
    NextQuoted(&Text, Unreadable, MAX_PATH);
    NextQuoted(&Text, Medium, MAX_PATH);

    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &Token))
    {
        if (GetTokenInformation(Token, TokenIntegrityLevel, Buffer, sizeof(Buffer), &Length))
        {
            PSID Sid = ((PTOKEN_MANDATORY_LABEL)Buffer)->Label.Sid;
            Report.Integrity = *GetSidSubAuthority(Sid, *GetSidSubAuthorityCount(Sid) - 1);
        }
        if (GetTokenInformation(Token, TokenPrivileges, Buffer, sizeof(Buffer), &Length))
            Report.Privileges = ((PTOKEN_PRIVILEGES)Buffer)->PrivilegeCount;
        CloseHandle(Token);
    }

    for (i = 0; i < sizeof(Buffer); i++) Buffer[i] = 0;
    if (!ReadFile(Input, Buffer, sizeof(Expected) - 1, &Length, NULL))
        Report.ReadHandle = GetLastError();
    else
    {
        Report.ReadHandle = Length == sizeof(Expected) - 1 ? 0 : 0xFFFF;
        for (i = 0; i < Length && i < sizeof(Expected) - 1; i++)
            if (Buffer[i] != (BYTE)Expected[i]) Report.ReadHandle = 0xFFFF;
    }

    Report.Unreadable = OpenError(Unreadable, GENERIC_READ);
    Report.WriteMedium = OpenError(Medium, GENERIC_WRITE);
    Report.ReadMedium = OpenError(Medium, GENERIC_READ);

    GetSystemDirectoryW(Command, MAX_PATH);
    lstrcatW(Command, L"\\cmd.exe /c exit 0");
    if (CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Pi))
    {
        TerminateProcess(Pi.hProcess, 0);
        CloseHandle(Pi.hProcess);
        CloseHandle(Pi.hThread);
    }
    else
        Report.Spawn = GetLastError();

    WriteFile(Pipe, &Report, sizeof(Report), &Written, NULL);
    return 0;
}
