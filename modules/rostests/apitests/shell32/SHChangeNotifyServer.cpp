/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The registration records that the change notification server of explorer accepts
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The test sends CN_REGISTER to the server window (the one SHChangeNotifyRegister uses) with a registration record in a
 * shared block, the way shell32 does it. These are the layouts and message numbers of the server of ReactOS, not of Windows:
 * the test skips when the server window is not there.
 */

#include "shelltest.h"
#include <strsafe.h>
#include <strsafe.h>

#define WM_DESKTOP_GET_CNOTIFY_SERVER (WM_USER + 25)
#define CN_REGISTER (WM_USER + 1)
#define CN_UNREGISTER (WM_USER + 2)
#define CN_DELIVER_NOTIFICATION (WM_USER + 3)
#define REGENTRY_MAGIC 0xB0B32D1E
#define WM_TEST_NOTIFY (WM_APP + 0x31)

typedef struct
{
    DWORD dwMagic, cbSize, nRegID;
    LONG lWnd;
    UINT uMsg;
    INT fSources;
    LONG fEvents;
    BOOL fRecursive;
    LONG lWndBroker;
    UINT ibPidl;
} TESTREGENTRY;

static int s_nGot = 0;

static LRESULT CALLBACK TestWndProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_TEST_NOTIFY)
    {
        s_nGot++;
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* A registration record without an item id list: all events of the shell level, delivered to hwnd as WM_TEST_NOTIFY */
static HANDLE MakeRecord(HWND hwndTarget, HWND hwndBroker, DWORD dwDestPID)
{
    TESTREGENTRY re;

    ZeroMemory(&re, sizeof(re));
    re.dwMagic = REGENTRY_MAGIC;
    re.cbSize = sizeof(re);
    re.nRegID = 0;
    re.lWnd = HandleToLong(hwndTarget);
    re.uMsg = WM_TEST_NOTIFY;
    re.fSources = SHCNRF_ShellLevel;
    re.fEvents = SHCNE_UPDATEITEM;
    re.lWndBroker = HandleToLong(hwndBroker);
    return SHAllocShared(&re, sizeof(re), dwDestPID);
}

/* The registration id that the server wrote into the record */
static UINT RecordId(HANDLE hRecord, DWORD dwOwnerPID)
{
    TESTREGENTRY *p = (TESTREGENTRY *)SHLockShared(hRecord, dwOwnerPID);
    UINT id = 0;

    if (p)
    {
        id = p->nRegID;
        SHUnlockShared(p);
    }
    return id;
}

START_TEST(SHChangeNotifyServer)
{
    WNDCLASSW wc;
    HWND hwndShell, hwndServer, hwndTest;
    DWORD dwServerPID = 0, dwShellPID = 0, dwPID = GetCurrentProcessId(), dwShellPID2;
    HANDLE hRecord;
    LRESULT ret;
    UINT id;
    WCHAR szFile[MAX_PATH];
    int i;

    hwndShell = GetShellWindow();
    if (!hwndShell)
    {
        skip("No shell window\n");
        return;
    }
    GetWindowThreadProcessId(hwndShell, &dwShellPID);
    hwndServer = (HWND)SendMessageW(hwndShell, WM_DESKTOP_GET_CNOTIFY_SERVER, TRUE, 0);
    if (!IsWindow(hwndServer))
    {
        skip("No change notification server window\n");
        return;
    }
    GetWindowThreadProcessId(hwndServer, &dwServerPID);
    ok(dwServerPID == dwShellPID, "The server is in process %lu, the shell in %lu\n", dwServerPID, dwShellPID);

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = TestWndProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"SHChangeNotifyServerTest";
    RegisterClassW(&wc);
    hwndTest = CreateWindowExW(0, wc.lpszClassName, NULL, WS_POPUP, 0, 0, 0, 0, NULL, NULL, wc.hInstance, NULL);
    ok(hwndTest != NULL, "CreateWindowEx failed\n");
    if (!hwndTest)
        return;

    /* A well-formed record registers, gets an id, receives the events and unregisters */
    hRecord = MakeRecord(hwndTest, NULL, dwServerPID);
    ok(hRecord != NULL, "SHAllocShared failed\n");
    ret = SendMessageW(hwndServer, CN_REGISTER, (WPARAM)hRecord, dwServerPID);
    ok(ret != FALSE, "CN_REGISTER of a well-formed record failed\n");
    id = RecordId(hRecord, dwServerPID);
    ok(id != 0, "The server gave no registration id\n");
    SHFreeShared(hRecord, dwServerPID);

    GetTempPathW(_countof(szFile), szFile);
    StringCchCatW(szFile, _countof(szFile), L"SHChangeNotifyServer.tmp");
    s_nGot = 0;
    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSH, szFile, NULL);
    for (i = 0; i < 20 && !s_nGot; i++)
    {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(100);
    }
    ok(s_nGot >= 1, "The registered window got no notification\n");

    ret = SendMessageW(hwndServer, CN_UNREGISTER, id, 0);
    ok(ret != FALSE, "CN_UNREGISTER of the id %u failed\n", id);
    ok(!SendMessageW(hwndServer, CN_UNREGISTER, id, 0), "The id %u is registered after CN_UNREGISTER\n", id);

    /* A block whose owner is not the server process: the server takes handles out of the process of the server only */
    hRecord = MakeRecord(hwndTest, NULL, dwPID);
    ok(hRecord != NULL, "SHAllocShared failed\n");
    ret = SendMessageW(hwndServer, CN_REGISTER, (WPARAM)hRecord, dwPID);
    ok(ret == FALSE, "CN_REGISTER of a record owned by another process was accepted\n");
    if (ret)
    {
        id = RecordId(hRecord, dwPID);
        if (id)
            SendMessageW(hwndServer, CN_UNREGISTER, id, 0);
    }
    SHFreeShared(hRecord, dwPID);

    /* The window of the server as the target of a registration */
    hRecord = MakeRecord(hwndServer, NULL, dwServerPID);
    ok(hRecord != NULL, "SHAllocShared failed\n");
    ret = SendMessageW(hwndServer, CN_REGISTER, (WPARAM)hRecord, dwServerPID);
    ok(ret == FALSE, "CN_REGISTER with the window of the server as the target was accepted\n");
    if (ret)
    {
        id = RecordId(hRecord, dwServerPID);
        if (id)
            SendMessageW(hwndServer, CN_UNREGISTER, id, 0);
    }
    SHFreeShared(hRecord, dwServerPID);

    /* A delivery ticket that names another process as its owner is refused, and the server does not close the handle
       value of wParam in that process: the handle of this process is still there afterwards */
    {
        HANDLE hEvent = CreateEventW(NULL, FALSE, FALSE, NULL);
        DWORD dwFlags = 0;

        ok(hEvent != NULL, "CreateEvent failed\n");
        if (hEvent)
        {
            ret = SendMessageW(hwndServer, CN_DELIVER_NOTIFICATION, (WPARAM)hEvent, dwPID);
            ok(ret == FALSE, "CN_DELIVER_NOTIFICATION of a ticket owned by another process was accepted\n");
            if (GetHandleInformation(hEvent, &dwFlags))
                CloseHandle(hEvent);
            else
                ok(0, "The server closed a handle of the sender\n");
        }
    }

    /* The shell is still there, in the same process */
    ok(IsWindow(hwndServer) && IsWindow(hwndShell), "The server or the shell window is gone\n");
    GetWindowThreadProcessId(hwndShell, &dwShellPID2);
    ok(dwShellPID2 == dwShellPID, "The shell is in process %lu, was in %lu\n", dwShellPID2, dwShellPID);

    DestroyWindow(hwndTest);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
