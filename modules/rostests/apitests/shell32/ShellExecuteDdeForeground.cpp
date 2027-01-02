/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     ShellExecuteEx of a file whose class opens it through DDE, in a program that is already running: the
 *              program's window is in the foreground, restored, when the command arrives
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The server is a second process of this test with a window of its own, the caller is this process with a window of
 * its own that has the foreground. The file type is our own (HKCU\Software\Classes\.ddefgtest). No input is injected.
 */

#include "shelltest.h"
#include <ddeml.h>
#include <stdio.h>
#include <strsafe.h>

#define DDEAPP      L"DdeFgTest"
#define SERVERCLASS L"DdeFgTestServer"
#define CALLERCLASS L"DdeFgTestCaller"
#define EXTKEY      L"Software\\Classes\\.ddefgtest"
#define PROGKEY     L"Software\\Classes\\DdeFgTestFile"
#define WM_QUERYSTATE (WM_APP + 1)

enum { STATE_EXECUTES, STATE_FOREGROUND_AT_EXECUTE, STATE_ACTIVATIONS, STATE_RESET };

static HWND s_hServer;
static LONG s_cExecutes, s_cActivations;
static BOOL s_bForegroundAtExecute;

static LRESULT CALLBACK ServerProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_ACTIVATEAPP && wParam)
        s_cActivations++;
    if (Msg == WM_QUERYSTATE)
    {
        switch (wParam)
        {
            case STATE_EXECUTES: return s_cExecutes;
            case STATE_FOREGROUND_AT_EXECUTE: return s_bForegroundAtExecute;
            case STATE_ACTIVATIONS: return s_cActivations;
            case STATE_RESET: s_cActivations = 0; return 0;
        }
    }
    if (Msg == WM_DESTROY)
        PostQuitMessage(0);
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static HDDEDATA CALLBACK
ServerDdeProc(UINT uType, UINT uFmt, HCONV hConv, HSZ hsz1, HSZ hsz2, HDDEDATA hData, ULONG_PTR d1, ULONG_PTR d2)
{
    if (uType == XTYP_CONNECT)
        return (HDDEDATA)TRUE;
    if (uType == XTYP_EXECUTE)
    {
        s_cExecutes++;
        s_bForegroundAtExecute = (GetForegroundWindow() == s_hServer);
        return (HDDEDATA)DDE_FACK;
    }
    return NULL;
}

static HWND MakeWindow(PCWSTR Class, WNDPROC Proc, int x, int y)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = Class;
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassW(&wc);
    return CreateWindowExW(0, Class, Class, WS_OVERLAPPEDWINDOW, x, y, 300, 200, NULL, NULL, wc.hInstance, NULL);
}

static void RunServer(BOOL bMinimised)
{
    DWORD idInst = 0;
    HSZ hszApp;
    MSG msg;

    if (DdeInitializeW(&idInst, ServerDdeProc, APPCLASS_STANDARD, 0) != DMLERR_NO_ERROR)
        return;
    s_hServer = MakeWindow(SERVERCLASS, ServerProc, 40, 40);
    ShowWindow(s_hServer, bMinimised ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE);
    hszApp = DdeCreateStringHandleW(idInst, DDEAPP, CP_WINUNICODE);
    DdeNameService(idInst, hszApp, 0, DNS_REGISTER);
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DdeNameService(idInst, hszApp, 0, DNS_UNREGISTER);
    DdeUninitialize(idInst);
}

static void Pump(DWORD ms)
{
    DWORD Start = GetTickCount();
    MSG msg;

    do
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(20);
    } while (GetTickCount() - Start < ms);
}

static LONG SetKey(PCWSTR Key, PCWSTR Value)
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

static void OpenWithRunningServer(PCWSTR Exe, PCWSTR File, BOOL bMinimised)
{
    PCSTR Case = bMinimised ? "minimised server" : "server behind";
    WCHAR Command[MAX_PATH + 64];
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    SHELLEXECUTEINFOW sei = { sizeof(sei) };
    HWND hServer = NULL, hCaller, hWnd, hAbove = NULL;
    BOOL bRet;
    int i;

    StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%s\" ShellExecuteDdeForeground %s", Exe,
                     bMinimised ? L"minimised" : L"behind");
    bRet = CreateProcessW(NULL, Command, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi);
    ok(bRet, "%s: CreateProcessW failed: %lu\n", Case, GetLastError());
    if (!bRet)
        return;
    for (i = 0; i < 100 && !(hServer = FindWindowW(SERVERCLASS, NULL)); i++)
        Sleep(100);
    ok(hServer != NULL, "%s: no server window\n", Case);
    Sleep(500);

    hCaller = MakeWindow(CALLERCLASS, DefWindowProcW, 120, 120);
    ShowWindow(hCaller, SW_SHOWNORMAL);
    SetForegroundWindow(hCaller);
    Pump(500);

    if (!hServer)
    {
        skip("%s: nothing to measure\n", Case);
    }
    else if (GetForegroundWindow() != hCaller)
    {
        skip("%s: the caller's window did not get the foreground\n", Case);
    }
    else
    {
        SendMessageW(hServer, WM_QUERYSTATE, STATE_RESET, 0);

        sei.fMask = SEE_MASK_FLAG_NO_UI;
        sei.hwnd = hCaller;
        sei.lpFile = File;
        sei.nShow = SW_SHOWNORMAL;
        bRet = ShellExecuteExW(&sei);
        ok(bRet, "%s: ShellExecuteExW failed: %lu\n", Case, GetLastError());
        Pump(1000);

        ok_long((LONG)SendMessageW(hServer, WM_QUERYSTATE, STATE_EXECUTES, 0), 1);
        ok(SendMessageW(hServer, WM_QUERYSTATE, STATE_FOREGROUND_AT_EXECUTE, 0),
           "%s: not in the foreground when the command arrived\n", Case);
        ok(GetForegroundWindow() == hServer, "%s: foreground %p, server %p\n", Case, GetForegroundWindow(), hServer);
        ok(!IsIconic(hServer), "%s: still minimised\n", Case);
        ok(SendMessageW(hServer, WM_QUERYSTATE, STATE_ACTIVATIONS, 0) != 0, "%s: not activated\n", Case);
        for (hWnd = GetTopWindow(NULL); hWnd; hWnd = GetWindow(hWnd, GW_HWNDNEXT))
        {
            if (hWnd == hServer || hWnd == hCaller)
            {
                hAbove = hWnd;
                break;
            }
        }
        ok(hAbove == hServer, "%s: the server is not above the caller\n", Case);
    }

    if (hServer)
        PostMessageW(hServer, WM_CLOSE, 0, 0);
    if (WaitForSingleObject(pi.hProcess, 5000) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    DestroyWindow(hCaller);
    Pump(200);
}

START_TEST(ShellExecuteDdeForeground)
{
    WCHAR Exe[MAX_PATH], Dir[MAX_PATH], File[MAX_PATH], Command[MAX_PATH + 16];
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HANDLE hFile;

    if (argc >= 3)
    {
        RunServer(!strcmp(argv[2], "minimised"));
        return;
    }

    GetModuleFileNameW(NULL, Exe, ARRAYSIZE(Exe));
    GetTempPathW(ARRAYSIZE(Dir), Dir);
    StringCchPrintfW(File, ARRAYSIZE(File), L"%sshlexec_dde_%lu.ddefgtest", Dir, GetCurrentProcessId());
    hFile = CreateFileW(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
        return;
    CloseHandle(hFile);

    /* The class command is not run: the server is there before the file is opened */
    StringCchPrintfW(Command, ARRAYSIZE(Command), L"\"%s\" -?", Exe);
    ok(SetKey(EXTKEY, L"DdeFgTestFile") == ERROR_SUCCESS, "registration failed\n");
    SetKey(PROGKEY L"\\shell\\open\\command", Command);
    SetKey(PROGKEY L"\\shell\\open\\ddeexec", L"[open(\"%1\")]");
    SetKey(PROGKEY L"\\shell\\open\\ddeexec\\application", DDEAPP);
    SetKey(PROGKEY L"\\shell\\open\\ddeexec\\topic", L"System");

    OpenWithRunningServer(Exe, File, FALSE);
    OpenWithRunningServer(Exe, File, TRUE);

    SHDeleteKeyW(HKEY_CURRENT_USER, EXTKEY);
    SHDeleteKeyW(HKEY_CURRENT_USER, PROGKEY);
    DeleteFileW(File);
}
