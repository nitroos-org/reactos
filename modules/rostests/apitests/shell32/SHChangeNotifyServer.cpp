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
#define REGENTRY_MAGIC 0xB0B32D1F
#define UNREGENTRY_MAGIC 0xB0B32D20
#define NEW_ID 0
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
    DWORD dwCookieLo, dwCookieHi;
} TESTREGENTRY;

typedef struct
{
    DWORD dwMagic;
    UINT nRegID;
    DWORD dwCookieLo, dwCookieHi;
} TESTUNREGENTRY;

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
static HANDLE MakeRecord(HWND hwndTarget, HWND hwndBroker, DWORD dwDestPID, UINT id = NEW_ID, DWORD lo = 0, DWORD hi = 0)
{
    TESTREGENTRY re;

    ZeroMemory(&re, sizeof(re));
    re.dwMagic = REGENTRY_MAGIC;
    re.cbSize = sizeof(re);
    re.nRegID = id;
    re.dwCookieLo = lo;
    re.dwCookieHi = hi;
    re.lWnd = HandleToLong(hwndTarget);
    re.uMsg = WM_TEST_NOTIFY;
    re.fSources = SHCNRF_ShellLevel;
    re.fEvents = SHCNE_UPDATEITEM;
    re.lWndBroker = HandleToLong(hwndBroker);
    return SHAllocShared(&re, sizeof(re), dwDestPID);
}

/* The registration id that the server wrote into the record */
static UINT RecordId(HANDLE hRecord, DWORD dwOwnerPID, DWORD *pLo = NULL, DWORD *pHi = NULL)
{
    TESTREGENTRY *p = (TESTREGENTRY *)SHLockShared(hRecord, dwOwnerPID);
    UINT id = 0;

    if (p)
    {
        id = p->nRegID;
        if (pLo)
            *pLo = p->dwCookieLo;
        if (pHi)
            *pHi = p->dwCookieHi;
        SHUnlockShared(p);
    }
    return id;
}

/* CN_UNREGISTER with a block that names the registration and its cookie; the server frees the block */
static LRESULT Unregister(HWND hwndServer, DWORD dwServerPID, UINT id, DWORD lo, DWORD hi, DWORD dwMagic = UNREGENTRY_MAGIC)
{
    TESTUNREGENTRY ue = { dwMagic, id, lo, hi };
    HANDLE hBlock = SHAllocShared(&ue, sizeof(ue), dwServerPID);

    if (!hBlock)
        return FALSE;
    return SendMessageW(hwndServer, CN_UNREGISTER, (WPARAM)hBlock, dwServerPID);
}

/* Sends one event and tells whether hwndTest got it */
static BOOL GetsEvent()
{
    WCHAR szFile[MAX_PATH];
    int i;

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
    return s_nGot >= 1;
}

START_TEST(SHChangeNotifyServer)
{
    WNDCLASSW wc;
    HWND hwndShell, hwndServer, hwndTest;
    DWORD dwServerPID = 0, dwShellPID = 0, dwPID = GetCurrentProcessId(), dwShellPID2;
    HANDLE hRecord;
    LRESULT ret;
    UINT id;
    DWORD lo = 0, hi = 0;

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
    id = RecordId(hRecord, dwServerPID, &lo, &hi);
    ok(id != 0, "The server gave no registration id\n");
    ok(lo != 0 || hi != 0, "The server gave no cookie\n");
    SHFreeShared(hRecord, dwServerPID);

    ok(GetsEvent(), "The registered window got no notification\n");

    /* The registration number alone, or with another cookie, does not end it */
    ok(!Unregister(hwndServer, dwServerPID, id, 0, 0), "CN_UNREGISTER without the cookie was accepted\n");
    ok(!Unregister(hwndServer, dwServerPID, id, lo ^ 1, hi), "CN_UNREGISTER with a wrong cookie was accepted\n");
    ok(!Unregister(hwndServer, dwServerPID, id, lo, hi ^ 1), "CN_UNREGISTER with a wrong cookie (high half) was accepted\n");
    ok(!Unregister(hwndServer, dwServerPID, id, lo, hi, REGENTRY_MAGIC), "CN_UNREGISTER with another magic was accepted\n");
    ok(!SendMessageW(hwndServer, CN_UNREGISTER, id, 0), "CN_UNREGISTER with the bare registration id was accepted\n");
    ok(GetsEvent(), "The registration ended without the cookie\n");

    /* A further entry of the registration needs the cookie too */
    hRecord = MakeRecord(hwndTest, NULL, dwServerPID, id, lo ^ 1, hi);
    ret = SendMessageW(hwndServer, CN_REGISTER, (WPARAM)hRecord, dwServerPID);
    ok(ret == FALSE, "An entry of an existing registration with a wrong cookie was accepted\n");
    SHFreeShared(hRecord, dwServerPID);
    hRecord = MakeRecord(hwndTest, NULL, dwServerPID, id, 0, 0);
    ret = SendMessageW(hwndServer, CN_REGISTER, (WPARAM)hRecord, dwServerPID);
    ok(ret == FALSE, "An entry of an existing registration without a cookie was accepted\n");
    SHFreeShared(hRecord, dwServerPID);

    /* A record of a new registration does not bring its own id or cookie */
    hRecord = MakeRecord(hwndTest, NULL, dwServerPID, NEW_ID, 0x1234, 0x5678);
    ret = SendMessageW(hwndServer, CN_REGISTER, (WPARAM)hRecord, dwServerPID);
    ok(ret == FALSE, "A new registration that brought its own cookie was accepted\n");
    if (ret)
    {
        DWORD lo2 = 0, hi2 = 0;
        UINT id2 = RecordId(hRecord, dwServerPID, &lo2, &hi2);
        Unregister(hwndServer, dwServerPID, id2, lo2, hi2);
    }
    SHFreeShared(hRecord, dwServerPID);

    ret = Unregister(hwndServer, dwServerPID, id, lo, hi);
    ok(ret != FALSE, "CN_UNREGISTER of the id %u failed\n", id);
    ok(!Unregister(hwndServer, dwServerPID, id, lo, hi), "The id %u is registered after CN_UNREGISTER\n", id);

    /* A block whose owner is not the server process: the server takes handles out of the process of the server only */
    hRecord = MakeRecord(hwndTest, NULL, dwPID);
    ok(hRecord != NULL, "SHAllocShared failed\n");
    ret = SendMessageW(hwndServer, CN_REGISTER, (WPARAM)hRecord, dwPID);
    ok(ret == FALSE, "CN_REGISTER of a record owned by another process was accepted\n");
    if (ret)
    {
        id = RecordId(hRecord, dwPID, &lo, &hi);
        if (id)
            Unregister(hwndServer, dwServerPID, id, lo, hi);
    }
    SHFreeShared(hRecord, dwPID);

    /* The window of the server as the target of a registration */
    hRecord = MakeRecord(hwndServer, NULL, dwServerPID);
    ok(hRecord != NULL, "SHAllocShared failed\n");
    ret = SendMessageW(hwndServer, CN_REGISTER, (WPARAM)hRecord, dwServerPID);
    ok(ret == FALSE, "CN_REGISTER with the window of the server as the target was accepted\n");
    if (ret)
    {
        id = RecordId(hRecord, dwServerPID, &lo, &hi);
        if (id)
            Unregister(hwndServer, dwServerPID, id, lo, hi);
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
