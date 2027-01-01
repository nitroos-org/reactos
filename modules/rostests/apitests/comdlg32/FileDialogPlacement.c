/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Where a file dialog appears
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * A file dialog appears with its top left corner at the top left corner of its owner's client area, whether the
 * owner is a window in the middle of the screen or a maximized one. This is asked of GetOpenFileName and
 * GetSaveFileName without a hook and of the item dialogs, shown for the first time by this program.
 */

#define COBJMACROS
#include <apitest.h>
#include <windows.h>
#include <stdio.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shobjidl.h>

static HWND g_Owner;
static UINT g_Ticks;
static BOOL g_Seen;
static RECT g_Rect;

static VOID CALLBACK Tick(HWND hWnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    HWND hDialog = NULL;
    DWORD Process;

    while ((hDialog = FindWindowExW(NULL, hDialog, L"#32770", NULL)))
    {
        GetWindowThreadProcessId(hDialog, &Process);
        if (Process == GetCurrentProcessId() && IsWindowVisible(hDialog) && GetWindow(hDialog, GW_OWNER) == g_Owner)
            break;
    }
    if (!hDialog)
        return;

    /* let it settle, then read where it is and close it */
    if (++g_Ticks < 4)
        return;
    g_Seen = GetWindowRect(hDialog, &g_Rect);
    PostMessageW(hDialog, WM_COMMAND, IDCANCEL, 0);
}

static void ShowOld(BOOL Save)
{
    WCHAR File[MAX_PATH] = L"";
    OPENFILENAMEW Ofn = { sizeof(Ofn) };

    Ofn.hwndOwner = g_Owner;
    Ofn.lpstrFilter = L"All files\0*.*\0";
    Ofn.lpstrFile = File;
    Ofn.nMaxFile = ARRAYSIZE(File);
    Ofn.Flags = OFN_EXPLORER;
    if (Save)
        GetSaveFileNameW(&Ofn);
    else
        GetOpenFileNameW(&Ofn);
}

static void ShowItem(BOOL Save)
{
    IFileDialog *Dialog;
    HRESULT hr;

    hr = CoCreateInstance(Save ? &CLSID_FileSaveDialog : &CLSID_FileOpenDialog, NULL, CLSCTX_INPROC_SERVER,
                          &IID_IFileDialog, (void **)&Dialog);
    ok(hr == S_OK, "CoCreateInstance returned %lx\n", hr);
    if (hr != S_OK)
        return;
    IFileDialog_Show(Dialog, g_Owner);
    IFileDialog_Release(Dialog);
}

#define LIMIT_MS 45000

/* A dialog the timer never finds keeps Show from returning: the process ends then. */
static DWORD WINAPI Watchdog(LPVOID Done)
{
    if (WaitForSingleObject(Done, LIMIT_MS) == WAIT_TIMEOUT)
    {
        ok(0, "the test did not end within %u seconds\n", LIMIT_MS / 1000);
        TerminateProcess(GetCurrentProcess(), 1);
    }
    return 0;
}

START_TEST(FileDialogPlacement)
{
    HANDLE Done = CreateEventW(NULL, TRUE, FALSE, NULL);
    HANDLE Thread = CreateThread(NULL, 0, Watchdog, Done, 0, NULL);
    static const char *Names[] = { "GetOpenFileName", "GetSaveFileName", "IFileOpenDialog", "IFileSaveDialog" };
    UINT_PTR Timer;
    int Maximized, Kind;
    POINT Origin;

    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    g_Owner = CreateWindowW(L"static", L"FileDialogPlacement", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 30, 500, 300,
                            NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(g_Owner != NULL, "no window\n");

    for (Maximized = 0; Maximized <= 1; Maximized++)
    {
        if (Maximized)
            ShowWindow(g_Owner, SW_MAXIMIZE);
        Origin.x = Origin.y = 0;
        ClientToScreen(g_Owner, &Origin);

        for (Kind = 0; Kind < ARRAYSIZE(Names); Kind++)
        {
            g_Ticks = 0;
            g_Seen = FALSE;
            Timer = SetTimer(g_Owner, 1, 250, Tick);
            if (Kind < 2)
                ShowOld(Kind == 1);
            else
                ShowItem(Kind == 3);
            KillTimer(g_Owner, Timer);

            ok(g_Seen, "%s: no dialog seen\n", Names[Kind]);
            if (!g_Seen)
                continue;
            trace("%s, maximized %d: %ldx%ld at %ld,%ld, owner's client origin %ld,%ld\n", Names[Kind], Maximized,
                  g_Rect.right - g_Rect.left, g_Rect.bottom - g_Rect.top, g_Rect.left, g_Rect.top, Origin.x, Origin.y);
            ok(g_Rect.left == Origin.x && g_Rect.top == Origin.y,
               "%s, maximized %d: the dialog is at %ld,%ld, not %ld,%ld\n", Names[Kind], Maximized,
               g_Rect.left, g_Rect.top, Origin.x, Origin.y);
        }
    }

    DestroyWindow(g_Owner);
    CoUninitialize();

    SetEvent(Done);
    WaitForSingleObject(Thread, 5000);
    CloseHandle(Thread);
    CloseHandle(Done);
}
