/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.0-or-later (https://spdx.org/licenses/LGPL-2.0-or-later)
 * PURPOSE:     What win32k tells a thread about itself in its TEB and PEB
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "../win32nt.h"
#include <winnls.h>

static void CheckClientInfo(const char *Who)
{
    PCLIENTINFO pci = GetWin32ClientInfo();
    DWORD Version = GetProcessVersion(0);

    ok(NtCurrentTeb()->Win32ThreadInfo != NULL, "%s: no Win32ThreadInfo\n", Who);
    ok(pci->ppi != NULL, "%s: no ppi\n", Who);
    ok(pci->dwExpWinVer == (DWORD)((HIWORD(Version) << 8) | LOWORD(Version)),
       "%s: dwExpWinVer %lx, process version %lx\n", Who, pci->dwExpWinVer, Version);
    ok(pci->hKL == GetKeyboardLayout(0), "%s: hKL %p, layout %p\n", Who, pci->hKL, GetKeyboardLayout(0));
    ok(pci->pDeskInfo != NULL, "%s: no pDeskInfo\n", Who);
    ok(pci->ulClientDelta != 0, "%s: no ulClientDelta\n", Who);
    ok(pci->pClientThreadInfo != NULL, "%s: no pClientThreadInfo\n", Who);
}

static DWORD WINAPI ConnectThread(PVOID Parameter)
{
    MSG msg;

    PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
    CheckClientInfo("second thread");
    return 0;
}

static void TestLayout(void)
{
    PCLIENTINFO pci = GetWin32ClientInfo();
    HKL Old = GetKeyboardLayout(0), New;

    New = LoadKeyboardLayoutW(L"00000407", 0);
    if (!New || New == Old)
    {
        skip("No second keyboard layout\n");
        return;
    }

    ok(ActivateKeyboardLayout(New, 0) != NULL, "ActivateKeyboardLayout failed, error %lu\n", GetLastError());
    ok(pci->hKL == New, "hKL %p, expected %p\n", pci->hKL, New);
    ActivateKeyboardLayout(Old, 0);
    ok(pci->hKL == Old, "hKL %p, expected %p\n", pci->hKL, Old);
    UnloadKeyboardLayout(New);
}

static void TestLastErrorAndLocale(void)
{
    HWND hWnd;
    HANDLE hData;

    SetLastError(0);
    ok(!ShowWindow((HWND)(ULONG_PTR)0xDEAD, SW_SHOW), "ShowWindow succeeded\n");
    ok(GetLastError() == ERROR_INVALID_WINDOW_HANDLE, "error %lu\n", GetLastError());

    hWnd = CreateWindowW(L"STATIC", L"locale", WS_POPUP, 0, 0, 10, 10, NULL, NULL, NULL, NULL);
    ok(hWnd != NULL, "CreateWindow failed\n");
    if (!hWnd || !OpenClipboard(hWnd))
    {
        skip("No clipboard\n");
    }
    else
    {
        EmptyClipboard();
        hData = GlobalAlloc(GMEM_MOVEABLE, 2 * sizeof(WCHAR));
        if (hData)
        {
            PWSTR Text = GlobalLock(hData);
            Text[0] = L'a';
            Text[1] = UNICODE_NULL;
            GlobalUnlock(hData);
            ok(SetClipboardData(CF_UNICODETEXT, hData) != NULL, "SetClipboardData failed\n");
        }
        CloseClipboard();

        ok(OpenClipboard(hWnd), "OpenClipboard failed\n");
        hData = GetClipboardData(CF_LOCALE);
        ok(hData != NULL, "No CF_LOCALE\n");
        if (hData)
        {
            LCID *pLocale = GlobalLock(hData);
            ok(*pLocale == GetThreadLocale(), "CF_LOCALE %lx, thread %lx\n", *pLocale, GetThreadLocale());
            GlobalUnlock(hData);
        }
        EmptyClipboard();
        CloseClipboard();
    }
    if (hWnd)
        DestroyWindow(hWnd);
}

static void TestServiceWindowStation(void)
{
    HWINSTA hWinSta;
    WCHAR Name[128];
    DWORD Size;

    /* A window station without a name is named after the logon session */
    hWinSta = CreateWindowStationW(NULL, 0, WINSTA_ALL_ACCESS, NULL);
    if (!hWinSta)
    {
        skip("CreateWindowStationW failed, error %lu\n", GetLastError());
        return;
    }
    Name[0] = UNICODE_NULL;
    ok(GetUserObjectInformationW(hWinSta, UOI_NAME, Name, sizeof(Name), &Size),
       "GetUserObjectInformationW failed, error %lu\n", GetLastError());
    ok(wcsncmp(Name, L"Service-0x", 10) == 0, "name %ls\n", Name);
    CloseWindowStation(hWinSta);
}

START_TEST(NtUserClientThreadInfo)
{
    HANDLE hThread;
    BOOL Wow64 = FALSE;

    /* What is looked at is laid out as ReactOS has it */
    if (!is_reactos())
    {
        skip("The client information of this system is laid out differently\n");
        return;
    }

    IsWow64Process(GetCurrentProcess(), &Wow64);

    ok(GetDesktopWindow() != NULL, "No desktop window\n");
    ok(NtCurrentPeb()->GdiSharedHandleTable != NULL, "No GDI handle table\n");

    if (Wow64)
    {
        skip("The client information of a WoW64 thread is not looked at\n");
    }
    else
    {
        CheckClientInfo("first thread");

        hThread = CreateThread(NULL, 0, ConnectThread, NULL, 0, NULL);
        ok(hThread != NULL, "CreateThread failed\n");
        if (hThread)
        {
            ok(WaitForSingleObject(hThread, 30000) == WAIT_OBJECT_0, "The thread did not end\n");
            CloseHandle(hThread);
        }

        TestLayout();
    }

    TestLastErrorAndLocale();
    TestServiceWindowStation();
}
