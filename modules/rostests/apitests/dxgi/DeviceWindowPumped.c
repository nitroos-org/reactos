/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A thread that creates a D3D11 device and never pumps messages owns no hung window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Programs create their device on threads that never pump messages (a renderer or GPU thread).
 * Whatever windows the device needs must not belong to that thread: a top-level window of a thread
 * that does not pump is reported hung after 5 seconds, and messages sent to it wait.
 * Windows 10 22H2 creates no top-level window for the device at all (measured from a non-interactive
 * session, where the process had none before and none during). The checks below hold either way:
 * no window of the creating thread, none of the process hung, every one answers.
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <winuser.h>
#define COBJMACROS
#include <d3d11.h>

typedef HRESULT (WINAPI *PFN_CREATE_DEVICE)(IDXGIAdapter *, D3D_DRIVER_TYPE, HMODULE, UINT,
                                            const D3D_FEATURE_LEVEL *, UINT, UINT, ID3D11Device **,
                                            D3D_FEATURE_LEVEL *, ID3D11DeviceContext **);
typedef BOOL (WINAPI *PFN_IS_HUNG_APP_WINDOW)(HWND);

#define MAX_WINDOWS 64

typedef struct _WINDOW_LIST
{
    UINT Count;
    HWND Windows[MAX_WINDOWS];
    DWORD Threads[MAX_WINDOWS];
} WINDOW_LIST;

typedef struct _WORKER
{
    PFN_CREATE_DEVICE pCreateDevice;
    HANDLE hCreated;
    HANDLE hRelease;
    HRESULT hr;
} WORKER;

static BOOL CALLBACK ListProcessWindows(HWND hWnd, LPARAM lParam)
{
    WINDOW_LIST *List = (WINDOW_LIST *)lParam;
    DWORD Pid = 0, Tid;

    Tid = GetWindowThreadProcessId(hWnd, &Pid);
    if (Pid == GetCurrentProcessId() && List->Count < MAX_WINDOWS)
    {
        List->Windows[List->Count] = hWnd;
        List->Threads[List->Count] = Tid;
        List->Count++;
    }
    return TRUE;
}

static void ListWindows(WINDOW_LIST *List)
{
    List->Count = 0;
    EnumWindows(ListProcessWindows, (LPARAM)List);
}

/* Creates the device, then waits without pumping until told to release it */
static DWORD WINAPI DeviceThread(LPVOID Param)
{
    WORKER *Worker = Param;
    ID3D11DeviceContext *Context = NULL;
    ID3D11Device *Device = NULL;
    D3D_FEATURE_LEVEL Level;

    Worker->hr = Worker->pCreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                       &Device, &Level, &Context);
    if (FAILED(Worker->hr))
    {
        Worker->hr = Worker->pCreateDevice(NULL, D3D_DRIVER_TYPE_WARP, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                           &Device, &Level, &Context);
    }
    SetEvent(Worker->hCreated);

    WaitForSingleObject(Worker->hRelease, INFINITE);
    if (Context)
        ID3D11DeviceContext_Release(Context);
    if (Device)
        ID3D11Device_Release(Device);
    return 0;
}

START_TEST(DeviceWindowPumped)
{
    PFN_IS_HUNG_APP_WINDOW pIsHungAppWindow;
    WINDOW_LIST Before, During, After;
    WORKER Worker = { 0 };
    HMODULE hD3d11, hUser32;
    DWORD Tid, Start, Elapsed;
    DWORD_PTR Result;
    HANDLE hThread;
    UINT i, j, Owned, Extra;
    BOOL Found;

    hD3d11 = LoadLibraryW(L"d3d11.dll");
    Worker.pCreateDevice = hD3d11 ? (PFN_CREATE_DEVICE)GetProcAddress(hD3d11, "D3D11CreateDevice") : NULL;
    hUser32 = GetModuleHandleW(L"user32.dll");
    pIsHungAppWindow = (PFN_IS_HUNG_APP_WINDOW)GetProcAddress(hUser32, "IsHungAppWindow");
    if (!Worker.pCreateDevice || !pIsHungAppWindow)
    {
        skip("no D3D11CreateDevice or IsHungAppWindow\n");
        return;
    }

    ListWindows(&Before);

    Worker.hCreated = CreateEventW(NULL, TRUE, FALSE, NULL);
    Worker.hRelease = CreateEventW(NULL, TRUE, FALSE, NULL);
    hThread = CreateThread(NULL, 0, DeviceThread, &Worker, 0, &Tid);
    ok(hThread != NULL, "CreateThread failed with %lu\n", GetLastError());
    if (!hThread)
        return;
    WaitForSingleObject(Worker.hCreated, INFINITE);
    if (FAILED(Worker.hr))
    {
        skip("D3D11CreateDevice failed with %08lx\n", Worker.hr);
        SetEvent(Worker.hRelease);
        WaitForSingleObject(hThread, INFINITE);
        CloseHandle(hThread);
        return;
    }

    /* A window that has not pumped for 5 seconds counts as hung */
    Sleep(6000);
    ListWindows(&During);

    Owned = 0;
    for (i = 0; i < During.Count; i++)
    {
        if (During.Threads[i] == Tid)
            Owned++;
        ok(!pIsHungAppWindow(During.Windows[i]), "window %p of thread %lx is hung\n",
           During.Windows[i], During.Threads[i]);
        Start = GetTickCount();
        ok(SendMessageTimeoutW(During.Windows[i], WM_NULL, 0, 0, SMTO_BLOCK, 1000, &Result) != 0,
           "window %p of thread %lx did not answer within 1 s\n", During.Windows[i], During.Threads[i]);
        Elapsed = GetTickCount() - Start;
        ok(Elapsed < 1000, "window %p answered in %lu ms\n", During.Windows[i], Elapsed);
    }
    ok(Owned == 0, "the thread that created the device owns %u top-level window(s)\n", Owned);

    SetEvent(Worker.hRelease);
    WaitForSingleObject(hThread, INFINITE);
    CloseHandle(hThread);

    /* The windows the device needed go away with it (asynchronously: allow a moment) */
    for (j = 0; j < 30; j++)
    {
        ListWindows(&After);
        Extra = 0;
        for (i = 0; i < After.Count; i++)
        {
            UINT k;

            Found = FALSE;
            for (k = 0; k < Before.Count; k++)
                Found |= (After.Windows[i] == Before.Windows[k]);
            if (!Found)
                Extra++;
        }
        if (Extra == 0)
            break;
        Sleep(100);
    }
    ok(Extra == 0, "%u top-level window(s) remain after the device was released\n", Extra);

    CloseHandle(Worker.hCreated);
    CloseHandle(Worker.hRelease);
}
