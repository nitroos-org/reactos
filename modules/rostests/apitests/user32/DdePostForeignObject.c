/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test the owner of a GDI object named in DDE data posted to another process
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * WM_DDE_DATA with CF_BITMAP data names a GDI handle. Posted to another process, an object the poster owns goes to
 * the receiving process; an object of a third process keeps its owner. The owner is read from the shared GDI handle
 * table. A copy of this program is the receiver, another one owns the third process's object.
 */

#include "precomp.h"
#include <dde.h>

#define WM_ROW_DONE (WM_APP + 1)

/* GDI_TABLE_ENTRY: kernel pointer, owner (DWORD), unique (USHORT, upper half of the handle), type (BYTE), user pointer */
static BYTE *GetHandleTable(void)
{
    BYTE *pPeb = *(BYTE **)((BYTE *)NtCurrentTeb() + (sizeof(void *) == 8 ? 0x60 : 0x30));
    return *(BYTE **)(pPeb + (sizeof(void *) == 8 ? 0xF8 : 0x94));
}

static BYTE *TableEntry(HGDIOBJ h)
{
    BYTE *pTable = GetHandleTable();
    return pTable ? pTable + ((ULONG_PTR)h & 0xFFFF) * (2 * sizeof(void *) + 8) : NULL;
}

static DWORD OwnerOf(HGDIOBJ h)
{
    BYTE *e = TableEntry(h);
    return e ? *(DWORD *)(e + sizeof(void *)) : 0xFFFFFFFF;
}

static LONG Received;

static LRESULT CALLBACK
ReceiverProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    UINT_PTR Lo, Hi;

    if (Msg == WM_DDE_DATA)
    {
        /* The data is taken and released; the object it names stays as the post left it */
        if (UnpackDDElParam(WM_DDE_DATA, lParam, &Lo, &Hi) && Lo)
            GlobalFree((HGLOBAL)Lo);
        FreeDDElParam(WM_DDE_DATA, lParam);
        PostMessageW((HWND)wParam, WM_ROW_DONE, 0, ++Received);
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static void RunChild(PCSTR Mode, PCSTR Arg)
{
    MSG msg;

    if (!strcmp(Mode, "receiver"))
    {
        HWND hwnd = CreateWindowExW(0, L"DdePostForeignObject", L"receiver", WS_POPUP, 0, 0, 10, 10,
                                    NULL, NULL, GetModuleHandleW(NULL), NULL);
        HANDLE Ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, Arg);
        DWORD End = GetTickCount() + 30000;

        /* The parent finds the window by its title */
        if (!hwnd || !Ready)
            ExitProcess(1);
        SetEvent(Ready);
        while ((LONG)(End - GetTickCount()) > 0)
        {
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            {
                if (msg.message == WM_QUIT)
                    ExitProcess(0);
                DispatchMessageW(&msg);
            }
            Sleep(5);
        }
        ExitProcess(0);
    }
    if (!strcmp(Mode, "owner"))
    {
        /* A bitmap of this process; its handle goes to the parent through the exit of an event wait */
        HBITMAP hbm = CreateBitmap(4, 4, 1, 32, NULL);
        HANDLE Ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, Arg);
        HANDLE Map = OpenFileMappingA(FILE_MAP_WRITE, FALSE, "DdePostForeignObjectHandle");
        HGDIOBJ *Shared = Map ? MapViewOfFile(Map, FILE_MAP_WRITE, 0, 0, sizeof(HGDIOBJ)) : NULL;

        if (!hbm || !Ready || !Shared)
            ExitProcess(1);
        *Shared = hbm;
        SetEvent(Ready);
        Sleep(30000);
        ExitProcess(0);
    }
}

static HANDLE StartChild(PCSTR Exe, PCSTR Mode, PCSTR Arg)
{
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char CmdLine[MAX_PATH + 96];

    sprintf(CmdLine, "\"%s\" DdePostForeignObject %s %s", Exe, Mode, Arg);
    if (!CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return NULL;
    CloseHandle(pi.hThread);
    return pi.hProcess;
}

/* Posts WM_DDE_DATA naming OBJECT to the receiver and waits until it has taken it */
static BOOL PostObject(HWND hwndReceiver, HWND hwndSelf, HGDIOBJ Object)
{
    HGLOBAL hData = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, FIELD_OFFSET(DDEDATA, Value) + sizeof(HGDIOBJ));
    DDEDATA *Data = hData ? GlobalLock(hData) : NULL;
    DWORD End = GetTickCount() + 10000;
    LONG Before = Received;
    MSG msg;

    if (!Data)
        return FALSE;
    ZeroMemory(Data, FIELD_OFFSET(DDEDATA, Value));
    Data->fRelease = TRUE;
    Data->cfFormat = CF_BITMAP;
    memcpy(Data->Value, &Object, sizeof(HGDIOBJ));
    GlobalUnlock(hData);
    if (!PostMessageW(hwndReceiver, WM_DDE_DATA, (WPARAM)hwndSelf,
                      PackDDElParam(WM_DDE_DATA, (UINT_PTR)hData, GlobalAddAtomW(L"DdePostForeignObjectItem"))))
        return FALSE;
    while (Received == Before && (LONG)(End - GetTickCount()) > 0)
    {
        if (PeekMessageW(&msg, hwndSelf, WM_ROW_DONE, WM_ROW_DONE, PM_REMOVE))
            Received = (LONG)msg.lParam;
        else
            Sleep(5);
    }
    return Received != Before;
}

START_TEST(DdePostForeignObject)
{
    WNDCLASSW wc = { 0 };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    char EventName[64];
    HANDLE Ready, Receiver, Owner, Map;
    HGDIOBJ *Shared, Foreign, Own;
    HWND hwnd, hwndReceiver;
    DWORD ReceiverPid = 0, OwnerBefore;
    BOOL bWow64 = FALSE;

    wc.lpfnWndProc = ReceiverProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DdePostForeignObject";
    RegisterClassW(&wc);
    if (argc >= 4)
    {
        RunChild(argv[2], argv[3]);
        return;
    }

    IsWow64Process(GetCurrentProcess(), &bWow64);
    if (!GetHandleTable() || bWow64)
    {
        skip("no GDI handle table to read\n");
        return;
    }

    hwnd = CreateWindowExW(0, wc.lpszClassName, L"poster", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    sprintf(EventName, "DdePostForeignObjectReady%lu", GetCurrentProcessId());
    Ready = CreateEventA(NULL, FALSE, FALSE, EventName);
    Map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(HGDIOBJ), "DdePostForeignObjectHandle");
    Shared = Map ? MapViewOfFile(Map, FILE_MAP_READ, 0, 0, sizeof(HGDIOBJ)) : NULL;
    ok(hwnd && Ready && Shared, "setup failed: %lu\n", GetLastError());
    if (!hwnd || !Ready || !Shared)
        return;

    Receiver = StartChild(argv[0], "receiver", EventName);
    ok(Receiver && WaitForSingleObject(Ready, 10000) == WAIT_OBJECT_0, "the receiver did not start\n");
    hwndReceiver = FindWindowW(wc.lpszClassName, L"receiver");
    ok(hwndReceiver != NULL, "no receiver window\n");
    GetWindowThreadProcessId(hwndReceiver, &ReceiverPid);
    Owner = StartChild(argv[0], "owner", EventName);
    ok(Owner && WaitForSingleObject(Ready, 10000) == WAIT_OBJECT_0, "the owner did not start\n");
    if (!hwndReceiver || !Owner)
        goto cleanup;

    /* A bitmap of this process goes to the receiver */
    Own = CreateBitmap(4, 4, 1, 32, NULL);
    ok(OwnerOf(Own) == GetCurrentProcessId(), "own bitmap owner %lu\n", OwnerOf(Own));
    ok(PostObject(hwndReceiver, hwnd, Own), "the receiver did not take the own bitmap\n");
    ok(OwnerOf(Own) == ReceiverPid, "own bitmap: owner %lu, expected the receiver %lu\n", OwnerOf(Own), ReceiverPid);

    /* A bitmap of a third process keeps its owner */
    Foreign = *Shared;
    OwnerBefore = OwnerOf(Foreign);
    ok(OwnerBefore != 0 && OwnerBefore != GetCurrentProcessId(), "third-party bitmap owner %lu\n", OwnerBefore);
    ok(PostObject(hwndReceiver, hwnd, Foreign), "the receiver did not take the third-party bitmap\n");
    ok(OwnerOf(Foreign) == OwnerBefore, "third-party bitmap: owner %lu, expected %lu\n", OwnerOf(Foreign), OwnerBefore);

cleanup:
    if (hwndReceiver)
        PostMessageW(hwndReceiver, WM_QUIT, 0, 0);
    if (Receiver)
    {
        ok(WaitForSingleObject(Receiver, 15000) == WAIT_OBJECT_0, "the receiver did not end\n");
        CloseHandle(Receiver);
    }
    if (Owner)
    {
        TerminateProcess(Owner, 0);
        CloseHandle(Owner);
    }
    UnmapViewOfFile(Shared);
    CloseHandle(Map);
    CloseHandle(Ready);
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
