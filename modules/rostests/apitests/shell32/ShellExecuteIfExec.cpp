/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ShellExecuteEx of a file whose open verb has a ddeexec\ifexec text: what the program gets
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The file type is our own (HKCU\Software\Classes\.os2wifx). Its program is user32's GUI test child: in the mode
 * "ddeserve" it is a DDE server that writes the text it gets to a result file and ends, in the mode "late" it has a
 * window and no DDE name, in the mode "exit" it ends. On an amd64 image it is the PE32 build.
 */

#include "shelltest.h"
#include <stdio.h>
#include <shlwapi.h>
#include <strsafe.h>

#define TYPE_KEY L"Software\\Classes\\Os2WifxFile"
#define EXT_KEY L"Software\\Classes\\.os2wifx"
#define NO_VALUE L"key without a value"

static WCHAR s_Server[MAX_PATH], s_File[MAX_PATH], s_Result[MAX_PATH];

static LONG SetKey(LPCWSTR Key, LPCWSTR Value)
{
    HKEY hKey;
    LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, Key, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL);

    if (r == ERROR_SUCCESS)
    {
        if (Value)
            r = RegSetValueExW(hKey, NULL, 0, REG_SZ, (const BYTE *)Value, (DWORD)(wcslen(Value) + 1) * sizeof(WCHAR));
        RegCloseKey(hKey);
    }
    return r;
}

/* Reads what the server got, waits for it at most this long. FALSE: it got nothing */
static BOOL ReadResult(LPWSTR Text, DWORD cbText, DWORD dwTimeout)
{
    DWORD dwStart = GetTickCount(), cbRead = 0;
    HANDLE hFile;

    ZeroMemory(Text, cbText);
    do
    {
        hFile = CreateFileW(s_Result, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (hFile != INVALID_HANDLE_VALUE)
        {
            ReadFile(hFile, Text, cbText - sizeof(WCHAR), &cbRead, NULL);
            CloseHandle(hFile);
            if (cbRead)
                return TRUE;
        }
        Sleep(50);
    } while (GetTickCount() - dwStart < dwTimeout);
    return FALSE;
}

static void EndProcess(HANDLE hProcess, BOOL bWait)
{
    if (!bWait || WaitForSingleObject(hProcess, 5000) != WAIT_OBJECT_0)
        TerminateProcess(hProcess, 1);
    WaitForSingleObject(hProcess, 5000);
    CloseHandle(hProcess);
}

/* pszExpected: the text that the server gets, with one %s for the file or none; NULL if it gets nothing */
static void Test(LPCWSTR pszMode, LPCWSTR pszIfExec, BOOL bRunning, LPCWSTR pszExpected)
{
    WCHAR Command[3 * MAX_PATH], Expected[MAX_PATH + 32], Got[512];
    SHELLEXECUTEINFOW info = { sizeof(info) };
    PROCESS_INFORMATION pi = { NULL };
    STARTUPINFOW si = { sizeof(si) };
    LPCWSTR pszName = pszIfExec ? pszIfExec : L"no key";
    BOOL bRet, bGot;

    DeleteFileW(s_Result);
    StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%s\" %s \"%s\"", s_Server, pszMode, s_Result);
    SHDeleteKeyW(HKEY_CURRENT_USER, TYPE_KEY);
    SetKey(TYPE_KEY L"\\shell\\open\\command", Command);
    SetKey(TYPE_KEY L"\\shell\\open\\ddeexec", L"[open(\"%1\")]");
    SetKey(TYPE_KEY L"\\shell\\open\\ddeexec\\application", L"Os2WfiiDde");
    SetKey(TYPE_KEY L"\\shell\\open\\ddeexec\\topic", L"system");
    if (pszIfExec)
        SetKey(TYPE_KEY L"\\shell\\open\\ddeexec\\ifexec", wcscmp(pszIfExec, NO_VALUE) ? pszIfExec : NULL);

    if (bRunning)
    {
        bRet = CreateProcessW(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
        ok(bRet, "CreateProcessW failed: %lu\n", GetLastError());
        if (!bRet)
            return;
        CloseHandle(pi.hThread);
        WaitForInputIdle(pi.hProcess, 10000);
    }

    info.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_FLAG_DDEWAIT | SEE_MASK_NOCLOSEPROCESS | SEE_MASK_WAITFORINPUTIDLE;
    info.lpVerb = L"open";
    info.lpFile = s_File;
    info.nShow = SW_SHOWNORMAL;
    bRet = ShellExecuteExW(&info);
    ok(bRet, "%ls, %ls, %d: ShellExecuteExW failed: %lu\n", pszMode, pszName, bRunning, GetLastError());
    ok((INT_PTR)info.hInstApp > 32, "%ls, %ls, %d: hInstApp %p\n", pszMode, pszName, bRunning, info.hInstApp);
    ok((info.hProcess != NULL) == !bRunning, "%ls, %ls, %d: hProcess %p\n", pszMode, pszName, bRunning, info.hProcess);

    bGot = ReadResult(Got, sizeof(Got), pszExpected ? 5000 : 1000);
    if (pszExpected)
    {
        StringCchPrintfW(Expected, ARRAYSIZE(Expected), pszExpected, s_File);
        ok(bGot && !wcscmp(Got, Expected), "%ls, %ls, %d: the server got \"%ls\", expected \"%ls\"\n",
           pszMode, pszName, bRunning, Got, Expected);
    }
    else
    {
        ok(!bGot, "%ls, %ls, %d: the server got \"%ls\", expected nothing\n", pszMode, pszName, bRunning, Got);
    }

    /* A server ends when it has got a text */
    if (info.hProcess)
        EndProcess(info.hProcess, bGot);
    if (pi.hProcess)
        EndProcess(pi.hProcess, bGot);
}

START_TEST(ShellExecuteIfExec)
{
    WCHAR Dir[MAX_PATH];
    HANDLE hFile;

    if (GetSystemWow64DirectoryW(s_Server, ARRAYSIZE(s_Server)))
        StringCchCatW(s_Server, ARRAYSIZE(s_Server), L"\\user32_wfii_child32.exe");
    else
    {
        GetModuleFileNameW(NULL, s_Server, ARRAYSIZE(s_Server));
        PathRemoveFileSpecW(s_Server);
        StringCchCatW(s_Server, ARRAYSIZE(s_Server), L"\\user32_wfii_child.exe");
    }
    if (GetFileAttributesW(s_Server) == INVALID_FILE_ATTRIBUTES)
    {
        skip("%ls is missing\n", s_Server);
        return;
    }

    GetTempPathW(ARRAYSIZE(Dir), Dir);
    StringCchPrintfW(s_File, ARRAYSIZE(s_File), L"%sshlexec_ifexec_%lu.os2wifx", Dir, GetCurrentProcessId());
    StringCchPrintfW(s_Result, ARRAYSIZE(s_Result), L"%sshlexec_ifexec_%lu.result", Dir, GetCurrentProcessId());
    hFile = CreateFileW(s_File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    CloseHandle(hFile);
    ok(SetKey(EXT_KEY, L"Os2WifxFile") == ERROR_SUCCESS, "registration failed\n");

    /* The shell starts the program: it gets the ifexec text, or the ddeexec text if there is none */
    Test(L"ddeserve", NULL, FALSE, L"[open(\"%s\")]");
    Test(L"ddeserve", L"", FALSE, L"[open(\"%s\")]");
    Test(L"ddeserve", L"[cmd]", FALSE, L"[cmd]");
    Test(L"ddeserve", L"[cmd \"%1\"]", FALSE, L"[cmd \"%s\"]");
    Test(L"ddeserve", L" ", FALSE, L" ");
    Test(L"ddeserve", L"[ ]", FALSE, L"[ ]");
    Test(L"ddeserve", L"[][]", FALSE, L"[][]");
    /* Only this one stands for no command */
    Test(L"ddeserve", L"[]", FALSE, NULL);

    /* A program that runs already gets the ddeexec text */
    Test(L"ddeserve", L"[cmd]", TRUE, L"[open(\"%s\")]");
    Test(L"ddeserve", L"[]", TRUE, L"[open(\"%s\")]");

    /* The started program is no server: the open has worked all the same */
    Test(L"late", L"[cmd]", FALSE, NULL);
    Test(L"late", L"[]", FALSE, NULL);
    /* Without an ifexec text too */
    Test(L"late", NULL, FALSE, NULL);
    Test(L"late", L"", FALSE, NULL);
    Test(L"late", NO_VALUE, FALSE, NULL);
    /* The program ends without a window */
    Test(L"exit", NULL, FALSE, NULL);
    Test(L"exit", L"", FALSE, NULL);

    SHDeleteKeyW(HKEY_CURRENT_USER, TYPE_KEY);
    SHDeleteKeyW(HKEY_CURRENT_USER, EXT_KEY);
    DeleteFileW(s_File);
    DeleteFileW(s_Result);
}
