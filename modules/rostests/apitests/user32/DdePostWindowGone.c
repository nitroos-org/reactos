/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test DDE data posted to a window of another process that is destroyed, with its thread, meanwhile
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A copy of this program is the receiver. For each round it makes a window on a new thread, lets the thread take its
 * messages for a few milliseconds (a different time each round), then destroys the window and ends the thread. This
 * program posts WM_DDE_DATA with a large data block to that window again and again meanwhile, so that posts are being
 * packed in this process while the window and its thread go away. Every post must either be taken or fail, and the
 * system must stay up.
 */

#include "precomp.h"
#include <dde.h>

#define ROUNDS 40
#define DATA_SIZE (1024 * 1024)

typedef struct
{
    HWND hwnd;          /* the receiver's window of this round */
    LONG Round;
    LONG Taken;         /* WM_DDE_DATA the receiver took, all rounds */
} SHARED_STATE;

static SHARED_STATE *State;

static LRESULT CALLBACK
ReceiverProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    UINT_PTR Lo, Hi;

    if (Msg == WM_DDE_DATA)
    {
        if (UnpackDDElParam(WM_DDE_DATA, lParam, &Lo, &Hi) && Lo)
            GlobalFree((HGLOBAL)Lo);
        FreeDDElParam(WM_DDE_DATA, lParam);
        InterlockedIncrement(&State->Taken);
        return 0;
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* One round of the receiver: a window that takes its messages for a while, then goes, with its thread */
static DWORD WINAPI ReceiverThread(LPVOID Param)
{
    HANDLE Ready = Param;
    DWORD End;
    HWND hwnd;
    MSG msg;

    hwnd = CreateWindowExW(0, L"DdePostWindowGone", L"receiver", WS_POPUP, 0, 0, 10, 10,
                           NULL, NULL, GetModuleHandleW(NULL), NULL);
    if (!hwnd)
        return 1;
    InterlockedExchangePointer((PVOID *)&State->hwnd, hwnd);
    SetEvent(Ready);
    End = GetTickCount() + 5 + (State->Round % 8) * 3;
    /* One message at a time, so that the end comes on time however fast the posts arrive */
    while ((LONG)(End - GetTickCount()) > 0)
    {
        if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    DestroyWindow(hwnd);
    return 0;
}

static int ReceiverProcess(PCSTR ReadyName, PCSTR GoName)
{
    HANDLE Ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, ReadyName);
    HANDLE Go = OpenEventA(SYNCHRONIZE, FALSE, GoName);
    LONG i;

    if (!Ready || !Go)
        return 1;
    for (i = 0; i < ROUNDS; i++)
    {
        HANDLE Thread;

        if (WaitForSingleObject(Go, 20000) != WAIT_OBJECT_0)
            return 2;
        State->Round = i;
        Thread = CreateThread(NULL, 0, ReceiverThread, Ready, 0, NULL);
        if (!Thread)
            return 3;
        WaitForSingleObject(Thread, 20000);
        CloseHandle(Thread);
    }
    return 0;
}

START_TEST(DdePostWindowGone)
{
    WNDCLASSW wc = { 0 };
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    char CmdLine[MAX_PATH + 128], ReadyName[64], GoName[64];
    HANDLE Ready, Go, Map;
    HWND hwndSelf;
    ATOM Item;
    LONG Round, Posted = 0, Refused = 0;
    DWORD Code = 0xFFFF;

    wc.lpfnWndProc = ReceiverProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DdePostWindowGone";
    RegisterClassW(&wc);

    Map = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof(SHARED_STATE), "DdePostWindowGoneState");
    State = Map ? MapViewOfFile(Map, FILE_MAP_WRITE, 0, 0, sizeof(SHARED_STATE)) : NULL;
    if (argc >= 5 && !strcmp(argv[2], "receiver"))
        ExitProcess(State ? ReceiverProcess(argv[3], argv[4]) : 4);
    ok(State != NULL, "no shared state: %lu\n", GetLastError());
    if (!State)
        return;
    ZeroMemory(State, sizeof(*State));

    hwndSelf = CreateWindowExW(0, wc.lpszClassName, L"poster", WS_POPUP, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    sprintf(ReadyName, "DdePostWindowGoneReady%lu", GetCurrentProcessId());
    sprintf(GoName, "DdePostWindowGoneGo%lu", GetCurrentProcessId());
    Ready = CreateEventA(NULL, FALSE, FALSE, ReadyName);
    Go = CreateEventA(NULL, FALSE, FALSE, GoName);
    Item = GlobalAddAtomW(L"DdePostWindowGoneItem");
    sprintf(CmdLine, "\"%s\" DdePostWindowGone receiver %s %s", argv[0], ReadyName, GoName);
    if (!hwndSelf || !Ready || !Go || !CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("setup failed: %lu\n", GetLastError());
        return;
    }

    for (Round = 0; Round < ROUNDS; Round++)
    {
        HWND hwnd;
        LONG Count;

        SetEvent(Go);
        if (WaitForSingleObject(Ready, 20000) != WAIT_OBJECT_0)
            break;
        hwnd = State->hwnd;
        /* Post until the window is gone: each post packs DATA_SIZE bytes in this process */
        for (Count = 0; Count < 5000; Count++)
        {
            HGLOBAL hData = GlobalAlloc(GMEM_MOVEABLE | GMEM_DDESHARE, DATA_SIZE);
            DDEDATA *Data = hData ? GlobalLock(hData) : NULL;

            if (!Data)
                break;
            ZeroMemory(Data, sizeof(DDEDATA));
            Data->fRelease = TRUE;
            Data->cfFormat = CF_TEXT;
            GlobalUnlock(hData);
            if (PostMessageW(hwnd, WM_DDE_DATA, (WPARAM)hwndSelf, PackDDElParam(WM_DDE_DATA, (UINT_PTR)hData, Item)))
            {
                /* The post has packed a copy of the data for the receiver */
                Posted++;
                GlobalFree(hData);
            }
            else
            {
                Refused++;
                GlobalFree(hData);
                if (!IsWindow(hwnd))
                    break;
            }
        }
    }

    ok(Round == ROUNDS, "the receiver stopped in round %ld\n", Round);
    ok(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0, "the receiver did not end\n");
    GetExitCodeProcess(pi.hProcess, &Code);
    ok(Code == 0, "the receiver ended with %lu\n", Code);
    ok(Posted > 0, "no post was taken\n");
    ok(Refused >= ROUNDS, "%ld posts refused in %d rounds\n", Refused, ROUNDS);
    trace("%ld posts, %ld refused, %ld taken\n", Posted, Refused, State->Taken);

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    GlobalDeleteAtom(Item);
    CloseHandle(Ready);
    CloseHandle(Go);
    DestroyWindow(hwndSelf);
    UnmapViewOfFile(State);
    CloseHandle(Map);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
