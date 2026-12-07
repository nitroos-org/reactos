/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test WM_DDE_DATA without a data handle between two processes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A DDE server tells a client of a warm link that an item changed with a WM_DDE_DATA whose data handle is NULL. Posted
 * to another process, the message goes through win32k's DDE post hook, which gets no data from user32 for it. A copy
 * of this program posts such messages (and one with data) to a window of the test; they must arrive as posted. Before
 * the fix win32k read the data of the message from a NULL buffer.
 */

#include "precomp.h"
#include <dde.h>

#define ROWS 3

static LONG NoHandle, WithData, Bad;
static ATOM Item;

static LRESULT CALLBACK
ClientProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    UINT_PTR Lo, Hi;

    if (Msg == WM_DDE_DATA)
    {
        if (!UnpackDDElParam(WM_DDE_DATA, lParam, &Lo, &Hi))
        {
            Bad++;
            return 0;
        }
        if ((ATOM)Hi != Item)
        {
            Bad++;
        }
        else if (!Lo)
        {
            NoHandle++;
        }
        else
        {
            DDEDATA *Data = GlobalLock((HGLOBAL)Lo);
            if (Data && Data->cfFormat == CF_TEXT && !strcmp((PCSTR)Data->Value, "value"))
                WithData++;
            else
                Bad++;
            if (Data)
                GlobalUnlock((HGLOBAL)Lo);
            GlobalFree((HGLOBAL)Lo);
        }
        FreeDDElParam(WM_DDE_DATA, lParam);
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static INT
ServerProcess(HWND hwndClient)
{
    HWND hwnd;
    HGLOBAL hData;
    DDEDATA *Data;
    INT i, Failures = 0;
    ATOM ServerItem;

    hwnd = CreateWindowExW(0, L"DdeDataWithoutHandle", L"server", WS_POPUP, 0, 0, 10, 10,
                           NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!hwnd)
        return 1;
    ServerItem = GlobalAddAtomW(L"DdeDataWithoutHandleItem");

    /* Warm link notices: no data handle */
    for (i = 0; i < ROWS; i++)
    {
        if (!PostMessageW(hwndClient, WM_DDE_DATA, (WPARAM)hwnd, PackDDElParam(WM_DDE_DATA, 0, ServerItem)))
            Failures++;
    }

    /* And data */
    hData = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, sizeof(DDEDATA) + sizeof("value"));
    Data = hData ? GlobalLock(hData) : NULL;
    if (!Data)
        return Failures + 1;
    ZeroMemory(Data, sizeof(DDEDATA));
    Data->fRelease = TRUE;
    Data->cfFormat = CF_TEXT;
    memcpy(Data->Value, "value", sizeof("value"));
    GlobalUnlock(hData);
    if (!PostMessageW(hwndClient, WM_DDE_DATA, (WPARAM)hwnd, PackDDElParam(WM_DDE_DATA, (UINT_PTR)hData, ServerItem)))
        Failures++;

    /* Let the client take the messages while this window exists */
    Sleep(3000);
    DestroyWindow(hwnd);
    GlobalDeleteAtom(ServerItem);
    return Failures;
}

START_TEST(DdeDataWithoutHandle)
{
    WNDCLASSW wc = { 0 };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char CmdLine[MAX_PATH + 64];
    HWND hwnd;
    DWORD End, Code = 0xFFFF;
    MSG msg;

    wc.lpfnWndProc = ClientProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DdeDataWithoutHandle";
    RegisterClassW(&wc);

    if (argc >= 4 && !strcmp(argv[2], "server"))
        ExitProcess(ServerProcess((HWND)(ULONG_PTR)strtoul(argv[3], NULL, 10)));

    hwnd = CreateWindowExW(0, wc.lpszClassName, L"client", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return;
    Item = GlobalAddAtomW(L"DdeDataWithoutHandleItem");

    sprintf(CmdLine, "\"%s\" DdeDataWithoutHandle server %lu", argv[0], (ULONG)(ULONG_PTR)hwnd);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("CreateProcess failed: %lu\n", GetLastError());
        DestroyWindow(hwnd);
        return;
    }

    End = GetTickCount() + 20000;
    while ((NoHandle < ROWS || WithData < 1) && (LONG)(End - GetTickCount()) > 0)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    }
    ok(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0, "the server did not end\n");
    GetExitCodeProcess(pi.hProcess, &Code);
    ok(Code == 0, "the server could not post %lu messages\n", Code);
    ok(NoHandle == ROWS, "%ld of %d WM_DDE_DATA without a handle arrived\n", NoHandle, ROWS);
    ok(WithData == 1, "%ld WM_DDE_DATA with data arrived\n", WithData);
    ok(Bad == 0, "%ld malformed WM_DDE_DATA\n", Bad);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    GlobalDeleteAtom(Item);
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
