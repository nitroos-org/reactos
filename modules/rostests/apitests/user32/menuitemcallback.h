/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Helpers for the rows that change the items of a menu from inside the messages of its tracking
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A popup menu with a sub-menu is tracked with posted keys. A message to the owner window (the site) changes the
 * menu (the action) at its n-th arrival in a round, on the top menu or on the sub-menu. Windows' answers are not
 * asserted: the process must live, every round must end, and the number of USER objects must not grow.
 */

#include "precomp.h"

#define ROUNDS 200
#define ROW_TIMEOUT 30000

enum { SITE_INIT, SITE_UNINIT, SITE_DRAW, SITE_MEASURE, SITE_SELECT, SITE_COUNT };
/* The action 0 is the one every user of this file has; the others are given by the row list (see RunTest) */
enum { ACT_DESTROYSUB, ACT_FIRST_EXTRA };

static const char *const SiteNames[SITE_COUNT] = { "initpopup", "uninitpopup", "drawitem", "measureitem", "menuselect" };

typedef void (*EXTRA_ACTION)(int Act, HMENU hMenu); /* Act counts from ACT_FIRST_EXTRA */
static const char *const *g_ExtraActs;
static UINT g_ExtraCount;
static EXTRA_ACTION g_ExtraAction;

static const char *
ActName(int Act)
{
    return Act == ACT_DESTROYSUB ? "destroysub" : g_ExtraActs[Act - ACT_FIRST_EXTRA];
}

static int g_Site, g_Act, g_Trigger, g_Count;
static HMENU g_Top, g_Sub, g_Victim;

static void
DoAction(HMENU hMenu)
{
    if (g_Act == ACT_DESTROYSUB)
    {
        if (IsMenu(g_Sub))
            DestroyMenu(g_Sub);
        return;
    }
    if (!IsMenu(hMenu))
        return;
    g_ExtraAction(g_Act, hMenu);
}

static void
Fire(int Site)
{
    if (Site != g_Site || g_Count++ != g_Trigger)
        return;
    DoAction(g_Victim);
}

static LRESULT CALLBACK
OwnerProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    switch (Msg)
    {
        case WM_INITMENUPOPUP:
            Fire(SITE_INIT);
            break;
        case WM_UNINITMENUPOPUP:
            Fire(SITE_UNINIT);
            break;
        case WM_MENUSELECT:
            Fire(SITE_SELECT);
            break;
        case WM_MEASUREITEM:
        {
            MEASUREITEMSTRUCT *mis = (MEASUREITEMSTRUCT *)lParam;
            mis->itemWidth = 60;
            mis->itemHeight = 18;
            Fire(SITE_MEASURE);
            return TRUE;
        }
        case WM_DRAWITEM:
        {
            DRAWITEMSTRUCT *dis = (DRAWITEMSTRUCT *)lParam;
            FillRect(dis->hDC, &dis->rcItem, GetSysColorBrush((dis->itemState & ODS_SELECTED) ? COLOR_HIGHLIGHT : COLOR_MENU));
            Fire(SITE_DRAW);
            return TRUE;
        }
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static VOID CALLBACK
EndMenuTimer(HWND hwnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hwnd, Id);
    EndMenu();
}

static void
PostKey(HWND hwnd, UINT vk)
{
    PostMessageW(hwnd, WM_KEYDOWN, vk, 0);
    PostMessageW(hwnd, WM_KEYUP, vk, 0);
}

static void
OneRound(HWND hwnd, int Round)
{
    MSG msg;
    int i;

    g_Top = CreatePopupMenu();
    g_Sub = CreatePopupMenu();
    for (i = 0; i < 3; i++)
        AppendMenuW(g_Sub, MF_OWNERDRAW, 100 + i, (LPCWSTR)(ULONG_PTR)i);
    AppendMenuW(g_Top, MF_OWNERDRAW | MF_POPUP, (UINT_PTR)g_Sub, (LPCWSTR)(ULONG_PTR)10);
    for (i = 0; i < 3; i++)
        AppendMenuW(g_Top, MF_OWNERDRAW, 200 + i, (LPCWSTR)(ULONG_PTR)(20 + i));

    g_Count = 0;
    g_Trigger = Round % 3;
    g_Victim = ((Round / 3) % 2) ? g_Sub : g_Top;

    PostKey(hwnd, VK_DOWN);
    PostKey(hwnd, VK_RIGHT);
    PostKey(hwnd, VK_DOWN);
    PostKey(hwnd, VK_DOWN);
    PostKey(hwnd, VK_LEFT);
    PostKey(hwnd, VK_DOWN);
    PostKey(hwnd, VK_RIGHT);
    PostKey(hwnd, VK_ESCAPE);
    PostKey(hwnd, VK_ESCAPE);
    PostKey(hwnd, VK_ESCAPE);

    SetTimer(hwnd, 1, 2000, EndMenuTimer);
    TrackPopupMenu(g_Top, TPM_LEFTALIGN | TPM_TOPALIGN, 50, 50, 0, hwnd, NULL);
    KillTimer(hwnd, 1);
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
    {
        if (msg.message >= WM_KEYFIRST && msg.message <= WM_KEYLAST)
            continue;
        DispatchMessageW(&msg);
    }

    if (IsMenu(g_Sub))
        DestroyMenu(g_Sub);
    if (IsMenu(g_Top))
        DestroyMenu(g_Top);
}

static void
RunRow(int Site, int Act)
{
    WNDCLASSW wc = { 0 };
    HWND hwnd;
    DWORD Before, After, Allowed;
    int Round;

    g_Site = Site;
    g_Act = Act;
    wc.lpfnWndProc = OwnerProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MenuItemCallback";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(0, wc.lpszClassName, L"owner", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 300,
                           NULL, NULL, wc.hInstance, NULL);
    ok(hwnd != NULL, "CreateWindowExW failed: %lu\n", GetLastError());
    if (!hwnd)
        return;

    /* A first round settles the lazily created objects */
    OneRound(hwnd, 0);
    Before = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    for (Round = 0; Round < ROUNDS; Round++)
        OneRound(hwnd, Round);
    After = GetGuiResources(GetCurrentProcess(), GR_USEROBJECTS);
    Allowed = 0;
    ok(After <= Before + Allowed, "%s/%s: USER objects %lu -> %lu after %d rounds\n",
       SiteNames[Site], ActName(Act), Before, After, ROUNDS);

    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}

/* argv: <exe> <test> [row <site> <action>] */
static BOOL
FindRow(const char *Name, int *Site, int *Act)
{
    int s, a;
    char Buffer[64];

    for (s = 0; s < SITE_COUNT; s++)
    {
        for (a = 0; a < (int)(ACT_FIRST_EXTRA + g_ExtraCount); a++)
        {
            sprintf(Buffer, "%s_%s", SiteNames[s], ActName(a));
            if (!strcmp(Buffer, Name))
            {
                *Site = s;
                *Act = a;
                return TRUE;
            }
        }
    }
    return FALSE;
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
        OutputDebugStringA(CommandLine);
        OutputDebugStringA("\n");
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

/* Extra: the names of the actions that the row list has besides destroysub, and what they do to a menu */
static void
RunTest(const char *TestName, const char *const *Rows, UINT Count, const char *const *Extra, UINT ExtraCount,
        EXTRA_ACTION ExtraAction)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    int Site, Act;

    g_ExtraActs = Extra;
    g_ExtraCount = ExtraCount;
    g_ExtraAction = ExtraAction;
    if (argc >= 4 && !strcmp(argv[2], "row"))
    {
        if (FindRow(argv[3], &Site, &Act))
            RunRow(Site, Act);
        else
            ok(0, "unknown row %s\n", argv[3]);
        return;
    }
    RunRows(TestName, Rows, Count);
}
