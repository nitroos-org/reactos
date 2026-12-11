/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A package worker that misbehaves, as one taken over by a package would: the mode is the value of the
 *              environment variable APPXSVC_BADWORKER_MODE
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <windows.h>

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

static void Send(HANDLE Pipe, BYTE Type, const BYTE *Data, DWORD Length)
{
    BYTE Header[5] = { Type, (BYTE)Length, (BYTE)(Length >> 8), (BYTE)(Length >> 16), (BYTE)(Length >> 24) };
    DWORD Written;

    WriteFile(Pipe, Header, 5, &Written, NULL);
    if (Data && Length) WriteFile(Pipe, Data, Length, &Written, NULL);
}

int main(void)
{
    PCWSTR Text = GetCommandLineW();
    WCHAR Mode[32];
    HANDLE Package, Pipe;
    static const BYTE Hello[4] = { 2, 0, 0, 0 };    /* APPXW_VERSION */

    if (*Text == L'"')
    {
        Text++;
        while (*Text && *Text != L'"') Text++;
        if (*Text) Text++;
    }
    else
        while (*Text && *Text != L' ') Text++;
    Package = (HANDLE)ParseHandle(&Text);
    Pipe = (HANDLE)ParseHandle(&Text);
    (void)Package;
    if (!GetEnvironmentVariableW(L"APPXSVC_BADWORKER_MODE", Mode, 32)) return 20;

    if (!lstrcmpW(Mode, L"exit5")) return 5;
    Send(Pipe, 1, Hello, 4);
    if (!lstrcmpW(Mode, L"crash"))
        *(volatile int *)0 = 1;
    else if (!lstrcmpW(Mode, L"hang"))
        Sleep(INFINITE);
    else if (!lstrcmpW(Mode, L"memory"))
    {
        /* asks for more than the job allows: the allocation fails, which is the row */
        PVOID p = VirtualAlloc(NULL, (SIZE_T)1024 * 1024 * 1024, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

        if (!p) return 3;
        Sleep(INFINITE);            /* the job's limit did not stop it: the service must */
    }
    else if (!lstrcmpW(Mode, L"child"))
    {
        STARTUPINFOW Si = { sizeof(Si) };
        PROCESS_INFORMATION Pi;
        WCHAR Command[MAX_PATH + 32];

        GetSystemDirectoryW(Command, MAX_PATH);
        lstrcatW(Command, L"\\cmd.exe /c exit 0");
        if (CreateProcessW(NULL, Command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &Si, &Pi))
        {
            TerminateProcess(Pi.hProcess, 0);
            return 9;
        }
        return 0;
    }
    else if (!lstrcmpW(Mode, L"oversize"))
        Send(Pipe, 2, NULL, 0x7fffffff);
    return 0;
}
