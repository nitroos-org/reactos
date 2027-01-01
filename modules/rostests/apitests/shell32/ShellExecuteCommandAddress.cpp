/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     What a program gets from the open command of a file type: %1, %u, other letters and variables
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The file type is our own (HKCU\Software\Classes\.os2wcaddr). Its open command is the command interpreter with "echo"
 * and the arguments under test, so the result file has the arguments as the program got them.
 */

#include "shelltest.h"
#include <stdio.h>
#include <shlwapi.h>
#include <strsafe.h>

static const struct
{
    LPCWSTR Arguments;  /* in the registry */
    LPCWSTR Expected;   /* F stands for the file */
    DWORD Type;
} Cases[] =
{
    { L"\"%1\"",                         L"\"F\"",                     REG_SZ },
    { L"/ou \"%u\" \"%1\"",              L"/ou \"\" \"F\"",            REG_SZ },
    { L"\"%1\" /ou \"%u\"",              L"\"F\" /ou \"\"",            REG_SZ },
    { L"\"%U\" \"%1\"",                  L"\"\" \"F\"",                REG_SZ },
    { L"%u %1",                          L"F",                         REG_SZ },
    { L"\"%u%1\"",                       L"\"F\"",                     REG_SZ },
    { L"\"%u\" \"%u\" \"%1\"",           L"\"\" \"\" \"F\"",           REG_SZ },
    /* a letter without a meaning stands for itself */
    { L"\"%z\" \"%1\"",                  L"\"z\" \"F\"",               REG_SZ },
    { L"\"%1\" \"%z\"",                  L"\"F\" \"z\"",               REG_SZ },
    /* no variables in a REG_SZ value */
    { L"\"%hbocmdset%\" \"%1\"",         L"\"0bocmdset\" \"F\"",       REG_SZ },
    { L"\"%hbocmdnotset%\" \"%1\"",      L"\"0bocmdnotset\" \"F\"",    REG_SZ },
    { L"\"%uhbocmdset%\" \"%1\"",        L"\"hbocmdset\" \"F\"",       REG_SZ },
    { L"\"%uhbocmdnotset%\" \"%1\"",     L"\"hbocmdnotset\" \"F\"",    REG_SZ },
    { L"\"%hbocmdset\" \"%1\"",          L"\"0bocmdset\" \"F\"",       REG_SZ },
    { L"\"%%\" \"%1\"",                  L"\"%\" \"F\"",               REG_SZ },
    { L"\"%\" \"%1\"",                   L"\"\" \"F\"",                REG_SZ },
    { L"\"%1%\"",                        L"\"F\"",                     REG_SZ },
    /* variables come first in a REG_EXPAND_SZ value */
    { L"\"%u\" \"%1\"",                  L"\"\" \"F\"",                REG_EXPAND_SZ },
    { L"\"%z\" \"%1\"",                  L"\"z\" \"F\"",               REG_EXPAND_SZ },
    { L"\"%hbocmdset%\" \"%1\"",         L"\"value\" \"F\"",           REG_EXPAND_SZ },
    { L"\"%hbocmdnotset%\" \"%1\"",      L"\"0bocmdnotset\" \"F\"",    REG_EXPAND_SZ },
    { L"\"%uhbocmdset%\" \"%1\"",        L"\"other value\" \"F\"",     REG_EXPAND_SZ },
};

static LONG SetKey(LPCWSTR Key, LPCWSTR Value, DWORD Type)
{
    HKEY hKey;
    LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, Key, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL);

    if (r == ERROR_SUCCESS)
    {
        r = RegSetValueExW(hKey, NULL, 0, Type, (const BYTE *)Value, (DWORD)(wcslen(Value) + 1) * sizeof(WCHAR));
        RegCloseKey(hKey);
    }
    return r;
}

static BOOL MakeFile(LPCWSTR File)
{
    HANDLE hFile = CreateFileW(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    CloseHandle(hFile);
    return TRUE;
}

/* The first line of the result file, without the space and the line end that the command interpreter writes */
static void ReadResult(LPCWSTR Result, LPWSTR Text, size_t cchText)
{
    char Buffer[2 * MAX_PATH] = "";
    DWORD Read = 0;
    HANDLE hFile = CreateFileW(Result, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

    if (hFile != INVALID_HANDLE_VALUE)
    {
        ReadFile(hFile, Buffer, sizeof(Buffer) - 1, &Read, NULL);
        CloseHandle(hFile);
    }
    Buffer[strcspn(Buffer, "\r\n")] = ANSI_NULL;
    StrTrimA(Buffer, " ");
    MultiByteToWideChar(CP_OEMCP, 0, Buffer, -1, Text, (int)cchText);
}

START_TEST(ShellExecuteCommandAddress)
{
    WCHAR Dir[MAX_PATH], File[MAX_PATH], Result[MAX_PATH], Shell[MAX_PATH], Command[4 * MAX_PATH], Expected[2 * MAX_PATH], Got[2 * MAX_PATH];
    size_t i, k, n;

    GetTempPathW(ARRAYSIZE(Dir), Dir);
    StringCchPrintfW(File, ARRAYSIZE(File), L"%sshlexec_caddr_%lu.os2wcaddr", Dir, GetCurrentProcessId());
    StringCchPrintfW(Result, ARRAYSIZE(Result), L"%sshlexec_caddr_%lu.result", Dir, GetCurrentProcessId());
    GetSystemDirectoryW(Shell, ARRAYSIZE(Shell));
    StringCchCatW(Shell, ARRAYSIZE(Shell), L"\\cmd.exe");
    ok(MakeFile(File), "CreateFileW failed: %lu\n", GetLastError());
    ok(SetKey(L"Software\\Classes\\.os2wcaddr", L"Os2WcaddrFile", REG_SZ) == ERROR_SUCCESS, "registration failed\n");
    SetEnvironmentVariableW(L"hbocmdset", L"value");
    SetEnvironmentVariableW(L"uhbocmdset", L"other value");

    for (i = 0; i < ARRAYSIZE(Cases); i++)
    {
        SHELLEXECUTEINFOW info = { sizeof(info) };
        BOOL bRet;

        StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%s\" /d /c echo %s > \"%s\"", Shell, Cases[i].Arguments, Result);
        SetKey(L"Software\\Classes\\Os2WcaddrFile\\shell\\open\\command", Command, Cases[i].Type);
        DeleteFileW(Result);

        info.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOCLOSEPROCESS;
        info.lpVerb = L"open";
        info.lpFile = File;
        info.nShow = SW_HIDE;
        bRet = ShellExecuteExW(&info);
        ok(bRet, "%ls: ShellExecuteExW failed: %lu\n", Cases[i].Arguments, GetLastError());
        ok(info.hProcess != NULL, "%ls: no process\n", Cases[i].Arguments);
        if (info.hProcess)
        {
            if (WaitForSingleObject(info.hProcess, 5000) != WAIT_OBJECT_0)
            {
                ok(FALSE, "%ls: the program does not end\n", Cases[i].Arguments);
                TerminateProcess(info.hProcess, 1);
            }
            CloseHandle(info.hProcess);
        }

        for (k = n = 0; Cases[i].Expected[k] && n + 1 < ARRAYSIZE(Expected); k++)
        {
            if (Cases[i].Expected[k] == L'F')
            {
                StringCchCopyW(Expected + n, ARRAYSIZE(Expected) - n, File);
                n += wcslen(Expected + n);
            }
            else
            {
                Expected[n++] = Cases[i].Expected[k];
            }
        }
        Expected[n] = UNICODE_NULL;
        ReadResult(Result, Got, ARRAYSIZE(Got));
        ok(!wcscmp(Got, Expected), "%ls: the program got %ls, expected %ls\n", Cases[i].Arguments, Got, Expected);
    }

    SetEnvironmentVariableW(L"hbocmdset", NULL);
    SetEnvironmentVariableW(L"uhbocmdset", NULL);
    SHDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\Os2WcaddrFile");
    SHDeleteKeyW(HKEY_CURRENT_USER, L"Software\\Classes\\.os2wcaddr");
    DeleteFileW(File);
    DeleteFileW(Result);
}
