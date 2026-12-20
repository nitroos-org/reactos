/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ShellExecuteEx of a file with SEE_MASK_CLASSKEY, the call Explorer makes for a double click: a verb with
 *              a ddeexec registration reaches its DDE server with the open, not only the command line
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Same server and registration as ShellExecuteDdeFirstTry, the class key is passed as an open handle
 * (hkeyClass) instead of being found by the file name. Without the DDE step the program starts, gets no
 * [open("file")] and the test waits 10 s for a result that never comes.
 *
 * The file type is our own (HKCU\Software\Classes\.os2wckey), its server our own: the "ddeserve" mode of user32's
 * GUI test child, in its PE32 build (SysWOW64\user32_wfii_child32.exe on an amd64 image, else the native
 * user32_wfii_child.exe). The server
 * takes 500 ms before it registers its DDE service and asks for its first message, as a large program does; the
 * shell starts it, waits for it to become idle (WaitForInputIdle) and then sends [open("file")]. The server writes
 * what it got to a result file.
 */

#include "shelltest.h"
#include <stdio.h>
#include <shlwapi.h>
#include <strsafe.h>

static LONG SetKey(LPCWSTR Key, LPCWSTR Value)
{
    HKEY hKey;
    LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, Key, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL);

    if (r == ERROR_SUCCESS)
    {
        r = RegSetValueExW(hKey, NULL, 0, REG_SZ, (const BYTE *)Value, (DWORD)(wcslen(Value) + 1) * sizeof(WCHAR));
        RegCloseKey(hKey);
    }
    return r;
}

START_TEST(ShellExecuteDdeClassKey)
{
    WCHAR Server[MAX_PATH], Dir[MAX_PATH], File[MAX_PATH], Result[MAX_PATH], Command[3 * MAX_PATH], Expected[MAX_PATH + 16];
    SHELLEXECUTEINFOW info = { sizeof(info) };
    char Got[1024] = "";
    HANDLE hFile;
    HKEY hkClass = NULL;
    DWORD Read = 0, i;
    BOOL bRet;

    if (GetSystemWow64DirectoryW(Server, ARRAYSIZE(Server)))
        StringCchCatW(Server, ARRAYSIZE(Server), L"\\user32_wfii_child32.exe");
    else
    {
        GetModuleFileNameW(NULL, Server, ARRAYSIZE(Server));
        PathRemoveFileSpecW(Server);
        StringCchCatW(Server, ARRAYSIZE(Server), L"\\user32_wfii_child.exe");
    }
    if (GetFileAttributesW(Server) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%ls is missing\n", Server);
        return;
    }

    GetTempPathW(ARRAYSIZE(Dir), Dir);
    StringCchPrintfW(File, ARRAYSIZE(File), L"%sshlexec_ddeck_%lu.os2wckey", Dir, GetCurrentProcessId());
    StringCchPrintfW(Result, ARRAYSIZE(Result), L"%sshlexec_ddeck_%lu.result", Dir, GetCurrentProcessId());
    DeleteFileW(Result);
    hFile = CreateFileW(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    CloseHandle(hFile);

    StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%s\" ddeserve \"%s\"", Server, Result);
    ok(SetKey(L"Software\\Classes\\.os2wckey", L"Os2WckeyFile") == ERROR_SUCCESS, "registration failed\n");
    SetKey(L"Software\\Classes\\Os2WckeyFile\\shell\\open\\command", Command);
    SetKey(L"Software\\Classes\\Os2WckeyFile\\shell\\open\\ddeexec", L"[open(\"%1\")]");
    SetKey(L"Software\\Classes\\Os2WckeyFile\\shell\\open\\ddeexec\\application", L"Os2WfiiDde");
    SetKey(L"Software\\Classes\\Os2WckeyFile\\shell\\open\\ddeexec\\topic", L"system");

    ok(RegOpenKeyExW(HKEY_CLASSES_ROOT, L"Os2WckeyFile", 0, KEY_READ, &hkClass) == ERROR_SUCCESS, "class key not found\n");
    info.fMask = SEE_MASK_CLASSKEY | SEE_MASK_FLAG_NO_UI | SEE_MASK_NOCLOSEPROCESS;
    info.hkeyClass = hkClass;
    info.lpVerb = L"open";
    info.lpFile = File;
    info.nShow = SW_SHOWNORMAL;
    bRet = ShellExecuteExW(&info);
    RegCloseKey(hkClass);
    ok(bRet, "ShellExecuteExW failed: %lu, hInstApp %p\n", GetLastError(), info.hInstApp);
    ok((INT_PTR)info.hInstApp > 32, "hInstApp %p\n", info.hInstApp);

    /* the server writes what it got and ends */
    for (i = 0; i < 100; i++)
    {
        hFile = CreateFileW(Result, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (hFile != INVALID_HANDLE_VALUE)
        {
            ReadFile(hFile, Got, sizeof(Got) - sizeof(WCHAR), &Read, NULL);
            CloseHandle(hFile);
            if (Read)
                break;
        }
        Sleep(100);
    }
    StringCchPrintfW(Expected, ARRAYSIZE(Expected), L"[open(\"%s\")]", File);
    Got[Read] = Got[Read + 1] = 0;
    ok(Read && !wcscmp((LPCWSTR)Got, Expected), "the server got \"%ls\", expected \"%ls\"\n", (LPCWSTR)Got, Expected);

    if (info.hProcess)
    {
        if (WaitForSingleObject(info.hProcess, 5000) != WAIT_OBJECT_0)
            TerminateProcess(info.hProcess, 1);
        CloseHandle(info.hProcess);
    }
    SHDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\Os2WckeyFile");
    SHDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\.os2wckey");
    DeleteFileW(File);
    DeleteFileW(Result);
}
