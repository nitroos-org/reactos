/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Helpers for the rows that remove or destroy a menu from the messages sent while it is in use
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The rows track a popup with two levels of sub-menus (top, mid, leaf) and, when the leaf is hidden again, the owner
 * deletes the item of the top menu that holds the mid menu: the keys, a mouse move or a mouse click make the tracking
 * leave the leaf. A row is a table entry: its keys, its mouse message, the object count it may leave, a hook that sees
 * the messages of the owner window, and what one round does when it is not the tracked popup. Windows' answers are not
 * asserted: the process must live, every round must end, a row that posts a mouse message must have reached the mouse
 * path, and the number of USER objects must not grow.
 */

#include "precomp.h"

#define HELD_ROUNDS 100
#define ROW_TIMEOUT 30000

typedef struct _HELD_ROW
{
    const char *Name;
    BOOL Left;          /* the left key brings the tracking back to the mid menu */
    UINT Mouse;         /* a mouse message posted at the top menu when the leaf is shown, or 0 */
    DWORD Allowed;      /* USER objects per round that the row may leave */
    /* sees the messages of the owner window first: returns TRUE when it has answered (*Result) */
    BOOL (*Hook)(HWND, UINT, WPARAM, LPARAM, LRESULT *);
    void (*Round)(void); /* what one round does instead of tracking the popup, or NULL */
    void (*Run)(const struct _HELD_ROW *); /* a row that runs in its own way, or NULL */
} HELD_ROW;

static const HELD_ROW *g_Row;
static int g_Inits;
static BOOL g_Fired;
static HWND g_Wnd;
static HMENU g_Top, g_Mid, g_Leaf;
static BOOL g_MouseHit, g_Missed, g_TimedOut;

/* The tracked menus: the owner takes the mid menu away, while it is shown and holds the leaf */
static void
RemoveMid(void)
{
    if (g_Fired)
        return;
    g_Fired = TRUE;
    if (IsMenu(g_Top))
        DeleteMenu(g_Top, 0, MF_BYPOSITION);
}

static void
PostKey(HWND hwnd, UINT vk)
{
    PostMessageW(hwnd, WM_KEYDOWN, vk, 0);
    PostMessageW(hwnd, WM_KEYUP, vk, 0);
}

/* Posts the mouse message at the middle of the item 1 of the top menu, in screen coordinates (what the tracking takes):
   the tracking looks at the mouse in the menu under it, and goes down to a sub-popup only when the mouse selected it */
static void
PostMouse(UINT Msg)
{
    RECT rc;

    if (!GetMenuItemRect(NULL, g_Top, 1, &rc))
        return;
    PostMessageW(g_Wnd, Msg, 0, MAKELPARAM((rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2));
}

/* The hook of the rows that remove the mid menu from the end of the leaf's hide (the message that says the leaf is
   gone) */
static BOOL
HookUninitRemoveMid(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam, LRESULT *Result)
{
    if (Msg == WM_UNINITMENUPOPUP && g_Inits >= 2)
        RemoveMid();
    return FALSE;
}

static LRESULT CALLBACK
OwnerProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    LRESULT Result;

    switch (Msg)
    {
        case WM_INITMENUPOPUP:
            /* the second popup is the leaf: the mid menu is shown */
            if (++g_Inits == 2 && g_Row->Mouse)
                PostMouse(g_Row->Mouse);
            break;
        case WM_UNINITMENUPOPUP:
            /* Nothing but the mouse message hides the leaf before the timer ends the tracking: the keys of the round
               end with the leaf shown. Then the keys that end the tracking are queued, so that they cannot come before
               the mouse message. */
            if (g_Row->Mouse && (HMENU)wParam == g_Leaf && !g_TimedOut && !g_MouseHit)
            {
                g_MouseHit = TRUE;
                PostKey(g_Wnd, VK_ESCAPE);
                PostKey(g_Wnd, VK_ESCAPE);
                PostKey(g_Wnd, VK_ESCAPE);
            }
            break;
        case WM_MEASUREITEM:
        {
            MEASUREITEMSTRUCT *mis = (MEASUREITEMSTRUCT *)lParam;
            mis->itemWidth = 60;
            mis->itemHeight = 18;
            if (g_Row->Hook)
                g_Row->Hook(hWnd, Msg, wParam, lParam, &Result);
            return TRUE;
        }
        case WM_DRAWITEM:
        {
            DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;
            FillRect(dis->hDC, &dis->rcItem, GetSysColorBrush(COLOR_MENU));
            if (g_Row->Hook)
                g_Row->Hook(hWnd, Msg, wParam, lParam, &Result);
            return TRUE;
        }
    }
    if (g_Row->Hook && g_Row->Hook(hWnd, Msg, wParam, lParam, &Result))
        return Result;
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static VOID CALLBACK
EndMenuTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    g_TimedOut = TRUE;
    EndMenu();
}

static void
Drain(void)
{
    MSG msg;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
    {
        if (msg.message >= WM_KEYFIRST && msg.message <= WM_KEYLAST)
            continue;
        DispatchMessageW(&msg);
    }
}

static void
TrackedRound(void)
{
    int i;

    g_Top = CreatePopupMenu();
    g_Mid = CreatePopupMenu();
    g_Leaf = CreatePopupMenu();
    for (i = 0; i < 3; i++)
        AppendMenuW(g_Leaf, MF_OWNERDRAW, 300 + i, (LPCWSTR)(ULONG_PTR)i);
    AppendMenuW(g_Mid, MF_OWNERDRAW | MF_POPUP, (UINT_PTR)g_Leaf, (LPCWSTR)(ULONG_PTR)10);
    AppendMenuW(g_Mid, MF_OWNERDRAW, 201, (LPCWSTR)(ULONG_PTR)11);
    AppendMenuW(g_Mid, MF_OWNERDRAW, 202, (LPCWSTR)(ULONG_PTR)12);
    AppendMenuW(g_Top, MF_OWNERDRAW | MF_POPUP, (UINT_PTR)g_Mid, (LPCWSTR)(ULONG_PTR)20);
    AppendMenuW(g_Top, MF_OWNERDRAW, 101, (LPCWSTR)(ULONG_PTR)21);

    g_Inits = 0;
    g_Fired = FALSE;
    g_MouseHit = FALSE;
    g_TimedOut = FALSE;

    /* the mid menu opens, then the leaf; then the tracking goes back to the mid menu */
    PostKey(g_Wnd, VK_DOWN);
    PostKey(g_Wnd, VK_RIGHT);
    PostKey(g_Wnd, VK_RIGHT);
    if (g_Row->Left)
        PostKey(g_Wnd, VK_LEFT);
    if (!g_Row->Mouse)
    {
        PostKey(g_Wnd, VK_ESCAPE);
        PostKey(g_Wnd, VK_ESCAPE);
        PostKey(g_Wnd, VK_ESCAPE);
    }

    SetTimer(g_Wnd, 1, 2000, EndMenuTimer);
    TrackPopupMenu(g_Top, TPM_LEFTALIGN | TPM_TOPALIGN, 50, 50, 0, g_Wnd, NULL);
    KillTimer(g_Wnd, 1);
    Drain();
    if (g_Row->Mouse && !g_MouseHit && !g_Missed)
    {
        /* a row that does not reach the mouse path does not test it */
        ok(0, "%s: the mouse message did not hide the leaf\n", g_Row->Name);
        g_Missed = TRUE;
    }

    if (IsMenu(g_Leaf))
        DestroyMenu(g_Leaf);
    if (IsMenu(g_Mid))
        DestroyMenu(g_Mid);
    if (IsMenu(g_Top))
        DestroyMenu(g_Top);
}

static void
RunRow(const HELD_ROW *Row)
{
    WNDCLASSW wc = { 0 };
    DWORD Before, After;
    int Round;

    g_Row = Row;
    if (Row->Run)
    {
        Row->Run(Row);
        return;
    }
    wc.lpfnWndProc = OwnerProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MenuHeld";
    RegisterClassW(&wc);
    g_Wnd = CreateWindowExW(0, wc.lpszClassName, L"owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 300,
                            NULL, NULL, wc.hInstance, NULL);
    ok(g_Wnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!g_Wnd)
        return;

    if (Row->Round)
        Row->Round();
    else
        TrackedRound();
    Before = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (Round = 0; Round < HELD_ROUNDS && !g_Missed; Round++)
    {
        if (Row->Round)
            Row->Round();
        else
            TrackedRound();
    }
    After = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    ok(After <= Before + Row->Allowed * HELD_ROUNDS, "%s: USER objects %lu -> %lu after %d rounds\n", Row->Name,
       Before, After, HELD_ROUNDS);

    DestroyWindow(g_Wnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}

/* Runs each of the rows in a process of its own */
static void
RunRows(const char *TestName, const char *const *Rows, UINT Count)
{
    char Self[MAX_PATH], CommandLine[MAX_PATH + 100];
    UINT i;

    GetModuleFileNameA(NULL, Self, sizeof(Self));
    for (i = 0; i < Count; i++)
    {
        STARTUPINFOA Startup = { sizeof(Startup) };
        PROCESS_INFORMATION Info;
        DWORD ExitCode = 0xDEADBEEF, Wait;

        sprintf(CommandLine, "\"%s\" %s row %s", Self, TestName, Rows[i]);
        if (!CreateProcessA(NULL, CommandLine, NULL, NULL, FALSE, 0, NULL, NULL, &Startup, &Info))
        {
            ok(0, "%s: CreateProcess failed, error %lu\n", Rows[i], GetLastError());
            continue;
        }
        Wait = WaitForSingleObject(Info.hProcess, ROW_TIMEOUT);
        if (Wait != WAIT_OBJECT_0)
        {
            TerminateProcess(Info.hProcess, 0xDEAD);
            WaitForSingleObject(Info.hProcess, 10000);
        }
        ok(Wait == WAIT_OBJECT_0, "%s: the row did not end in %d ms\n", Rows[i], ROW_TIMEOUT);
        GetExitCodeProcess(Info.hProcess, &ExitCode);
        ok(ExitCode == 0, "%s: exit code %#lx\n", Rows[i], ExitCode);
        CloseHandle(Info.hThread);
        CloseHandle(Info.hProcess);
    }
}

static void
RunTest(const char *TestName, const HELD_ROW *Rows, UINT Count)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    UINT i;

    if (argc >= 4 && !strcmp(argv[2], "row"))
    {
        for (i = 0; i < Count; i++)
        {
            if (!strcmp(argv[3], Rows[i].Name))
            {
                RunRow(&Rows[i]);
                return;
            }
        }
        ok(0, "unknown row %s\n", argv[3]);
        return;
    }
    {
        const char *Names[16];

        ok(Count <= ARRAYSIZE(Names), "%s: %u rows, the list has room for %u\n", TestName, Count, (UINT)ARRAYSIZE(Names));
        for (i = 0; i < Count && i < ARRAYSIZE(Names); i++)
            Names[i] = Rows[i].Name;
        RunRows(TestName, Names, i);
    }
}
