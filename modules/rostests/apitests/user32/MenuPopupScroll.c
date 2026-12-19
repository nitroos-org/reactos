/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A popup menu with more items than the screen can show: window position and keyboard
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (800x600, popup of 40 items at (100,100), own probe): the menu window is 590 px high and at
 * the very top of the screen (it is not placed above it), Down on the last item selects the first one, Up with no
 * selection selects the last one, Enter returns the id of the selected item and Escape returns 0. The test replays
 * that key sequence with a timer that posts the keys to the menu loop of the thread. It is skipped when the 40 items
 * fit on the screen.
 */

#include "precomp.h"

#define ITEMS       40
#define FIRST_ID    101
#define STEP_MS     20
#define FAILSAFE_MS 20000

typedef struct
{
    UINT Scenario;      /* 0: Down past the last item, then Enter; 1: Up from no selection, then Escape; 2: Escape; 3: Down, End, Home, PageDown, PageUp, Down, Escape */
    UINT Step;
    UINT Selects;       /* WM_MENUSELECT seen */
    UINT LastId;
    UINT Waiting;       /* the Selects value the next key must exceed */
    BOOL Inspected;
    RECT MenuRect;
    BOOL Found;
    UINT Wrapped;       /* id seen after Down on the last item */
    UINT BadOrder;      /* Down that did not select the next id */
    INT Pitch;          /* the height of an item, from GetMenuItemRect */
    UINT SelectsAfterKeys; /* WM_MENUSELECT seen after Down and End, Home, PageDown, PageUp, Down */
    UINT IdAfterKeys;
} SCROLLSTATE;
static HMENU g_hMenu;

static SCROLLSTATE g_State;

static LRESULT CALLBACK
OwnerProc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_MENUSELECT && (HIWORD(wParam) != 0xFFFF))
    {
        g_State.Selects++;
        g_State.LastId = LOWORD(wParam);
    }
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

static VOID
PostKey(HWND hWnd, WORD Vk)
{
    PostMessageW(hWnd, WM_KEYDOWN, Vk, 0);
    PostMessageW(hWnd, WM_KEYUP, Vk, 0xC0000001);
}

static VOID CALLBACK
FailsafeTimer(HWND hWnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    KillTimer(hWnd, Id);
    PostMessageW(hWnd, WM_CANCELMODE, 0, 0);
}

static BOOL CALLBACK
FindMenuProc(HWND hWnd, LPARAM lParam)
{
    WCHAR Class[16];

    if (IsWindowVisible(hWnd) && GetClassNameW(hWnd, Class, ARRAYSIZE(Class)) && !lstrcmpW(Class, L"#32768"))
    {
        *(HWND *)lParam = hWnd;
        return FALSE;
    }
    return TRUE;
}

/* The visible menu window of this thread */
static HWND
FindMenuWindow(void)
{
    HWND hMenu = NULL;

    EnumThreadWindows(GetCurrentThreadId(), FindMenuProc, (LPARAM)&hMenu);
    return hMenu;
}

static VOID CALLBACK
StepTimer(HWND hWnd, UINT Msg, UINT_PTR Id, DWORD Time)
{
    SCROLLSTATE *s = &g_State;
    HWND hMenu;

    if (!s->Inspected)
    {
        hMenu = FindMenuWindow();
        if (!hMenu)
            return;
        s->Found = GetWindowRect(hMenu, &s->MenuRect);
        {
            RECT r0, r1;

            if (g_hMenu && GetMenuItemRect(hWnd, g_hMenu, 0, &r0) && GetMenuItemRect(hWnd, g_hMenu, 1, &r1))
                s->Pitch = r1.top - r0.top;
        }
        s->Inspected = TRUE;
    }

    /* one key at a time: the next one goes when the previous one has changed the selection */
    if (s->Step > 0 && s->Selects <= s->Waiting && s->Step <= ITEMS + 1)
        return;

    if (s->Scenario == 3)
    {
        /* one Down selects item 1; End, Home, PageDown and PageUp are posted together, and a Down after them must go to
           item 2: nothing was selected or scrolled by the four keys (measured on Windows 10) */
        if (s->Step == 0)
        {
            s->Waiting = s->Selects;
            PostKey(hWnd, VK_DOWN);
        }
        else if (s->Step == 1)
        {
            PostKey(hWnd, VK_END);
            PostKey(hWnd, VK_HOME);
            PostKey(hWnd, VK_NEXT);
            PostKey(hWnd, VK_PRIOR);
            s->Waiting = s->Selects;
            PostKey(hWnd, VK_DOWN);
        }
        else if (s->Step == 2)
        {
            s->SelectsAfterKeys = s->Selects;
            s->IdAfterKeys = s->LastId;
            PostKey(hWnd, VK_ESCAPE);
        }
    }
    else if (s->Scenario == 2)
    {
        PostKey(hWnd, VK_ESCAPE);
    }
    else if (s->Scenario == 0)
    {
        if (s->Step >= 1 && s->Step <= ITEMS)
        {
            if (s->LastId != FIRST_ID + s->Step - 1)
                s->BadOrder++;
        }
        else if (s->Step == ITEMS + 1)
        {
            s->Wrapped = s->LastId;
        }

        if (s->Step < ITEMS + 1)
        {
            s->Waiting = s->Selects;
            PostKey(hWnd, VK_DOWN);
        }
        else if (s->Step == ITEMS + 1)
        {
            PostKey(hWnd, VK_RETURN);
        }
    }
    else
    {
        if (s->Step == 0)
        {
            s->Waiting = s->Selects;
            PostKey(hWnd, VK_UP);
        }
        else if (s->Step == 1)
        {
            PostKey(hWnd, VK_ESCAPE);
        }
    }
    s->Step++;
}

static UINT
Track(HWND hWnd, UINT Scenario, UINT Items, UINT CyMax, INT AskY)
{
    HMENU hMenu = CreatePopupMenu();
    WCHAR Text[16];
    UINT i, Cmd;

    g_hMenu = hMenu;

    for (i = 1; i <= Items; i++)
    {
        wsprintfW(Text, L"Item %02u", i);
        AppendMenuW(hMenu, MF_STRING, FIRST_ID - 1 + i, Text);
    }
    if (CyMax)
    {
        MENUINFO Info = { sizeof(Info), MIM_MAXHEIGHT, 0, CyMax };

        SetMenuInfo(hMenu, &Info);
    }

    /* A pointer left over the place of the menu by an earlier test would select an item when the menu opens */
    SetCursorPos(GetSystemMetrics(SM_CXSCREEN) - 1, GetSystemMetrics(SM_CYSCREEN) - 1);

    ZeroMemory(&g_State, sizeof(g_State));
    g_State.Scenario = Scenario;
    SetTimer(hWnd, 1, STEP_MS, StepTimer);
    SetTimer(hWnd, 2, FAILSAFE_MS, FailsafeTimer);
    SetForegroundWindow(hWnd);
    Cmd = TrackPopupMenu(hMenu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, 100, AskY, 0, hWnd, NULL);
    KillTimer(hWnd, 1);
    KillTimer(hWnd, 2);
    DestroyMenu(hMenu);
    g_hMenu = NULL;
    return Cmd;
}

START_TEST(MenuPopupScroll)
{
    WNDCLASSW Class = { 0 };
    HWND hWnd;
    UINT Cmd;
    INT ScreenCy = GetSystemMetrics(SM_CYSCREEN);

    Class.lpfnWndProc = OwnerProc;
    Class.hInstance = GetModuleHandleW(NULL);
    Class.lpszClassName = L"MenuPopupScrollOwner";
    RegisterClassW(&Class);
    hWnd = CreateWindowW(Class.lpszClassName, L"owner", WS_POPUP | WS_VISIBLE, 0, 0, 200, 100, NULL, NULL, Class.hInstance, NULL);
    if (!hWnd)
    {
        skip("no window\n");
        return;
    }

    Cmd = Track(hWnd, 0, ITEMS, 0, 100);
    if (!g_State.Found)
    {
        skip("the menu window was not found\n");
        DestroyWindow(hWnd);
        return;
    }
    trace("screen cy %d, menu window (%ld,%ld)-(%ld,%ld)\n", ScreenCy,
          g_State.MenuRect.left, g_State.MenuRect.top, g_State.MenuRect.right, g_State.MenuRect.bottom);
    if (g_State.MenuRect.bottom - g_State.MenuRect.top < ScreenCy - 40)
    {
        skip("the 40 items fit on a screen of %d px\n", ScreenCy);
        DestroyWindow(hWnd);
        return;
    }

    ok(g_State.MenuRect.top >= 0, "the menu window starts above the screen: top %ld\n", g_State.MenuRect.top);
    ok(g_State.MenuRect.bottom <= ScreenCy, "the menu window ends below the screen: bottom %ld, screen %d\n",
       g_State.MenuRect.bottom, ScreenCy);
    ok(g_State.BadOrder == 0, "Down did not select the next item %u times\n", g_State.BadOrder);
    ok(g_State.Wrapped == FIRST_ID, "Down on the last item selected %u, expected %u\n", g_State.Wrapped, FIRST_ID);
    ok(Cmd == FIRST_ID, "Enter returned %u, expected %u\n", Cmd, FIRST_ID);

    /* A scrolling popup starts at the top of the monitor and has a whole number of items that fit the monitor: one more
       item would not (measured on Windows 10) */
    ok(g_State.MenuRect.top == 0, "the scrolling menu window starts at y %ld, expected 0\n", g_State.MenuRect.top);
    if (g_State.Pitch > 0)
        ok(g_State.MenuRect.bottom - g_State.MenuRect.top + g_State.Pitch > ScreenCy,
           "the scrolling menu window is %ld px high, an item of %d px more would still fit on %d px\n",
           g_State.MenuRect.bottom - g_State.MenuRect.top, g_State.Pitch, ScreenCy);

    Cmd = Track(hWnd, 1, ITEMS, 0, 100);
    ok(g_State.LastId == FIRST_ID + ITEMS - 1, "Up from no selection selected %u, expected %u\n",
       g_State.LastId, FIRST_ID + ITEMS - 1);
    ok(Cmd == 0, "Escape returned %u, expected 0\n", Cmd);

    /* A menu with a height of its own (MIM_MAXHEIGHT) scrolls at that height and stays where it was asked for (ours: the
       height and the place of such a menu are not measured on Windows) */
    if (ScreenCy >= 300 + 200 + 100)
    {
        Track(hWnd, 2, 60, 200, 300);
        if (g_State.Found)
        {
            trace("menu with cyMax 200 asked at y 300: window (%ld,%ld)-(%ld,%ld)\n", g_State.MenuRect.left,
                  g_State.MenuRect.top, g_State.MenuRect.right, g_State.MenuRect.bottom);
            ok(g_State.MenuRect.top == 300, "the window of a menu with cyMax 200 asked at y 300 is at y %ld\n",
               g_State.MenuRect.top);
            ok(g_State.MenuRect.bottom - g_State.MenuRect.top < 300, "the window of a menu with cyMax 200 is %ld px high\n",
               g_State.MenuRect.bottom - g_State.MenuRect.top);
        }
        else
        {
            skip("the menu window was not found\n");
        }
    }

    /* End, Home, Page Down and Page Up do nothing in a popup menu (measured on Windows 10) */
    Track(hWnd, 3, ITEMS, 0, 100);
    ok(g_State.SelectsAfterKeys == 2, "the keys End, Home, Page Down and Page Up changed the selection: %u selections\n",
       g_State.SelectsAfterKeys);
    ok(g_State.IdAfterKeys == FIRST_ID + 1, "Down after End, Home, Page Down, Page Up selected %u, expected %u\n",
       g_State.IdAfterKeys, FIRST_ID + 1);

    /* A popup that fits without arrows and would cross the bottom of the work area is moved up to end at the bottom of
       the work area, not of the monitor (measured on Windows 10) */
    {
        RECT Work;
        INT WorkCy, Pitch, Count, Height;

        SystemParametersInfoW(SPI_GETWORKAREA, 0, &Work, 0);
        WorkCy = Work.bottom - Work.top;
        if (Work.bottom >= ScreenCy || Work.top != 0)
        {
            skip("the work area ends at the bottom of the screen\n");
        }
        else
        {
            Track(hWnd, 2, 10, 0, 100);
            Pitch = 0;
            if (g_State.Found)
            {
                Height = g_State.MenuRect.bottom - g_State.MenuRect.top;
                Pitch = Height; /* 10 items and the frame, to estimate the item */
            }
            Count = Pitch ? (WorkCy * 3 / 4) / (Pitch / 10) : 0;
            if (Count < 2)
            {
                skip("no menu size\n");
            }
            else
            {
                Track(hWnd, 2, Count, 0, 100);
                Height = g_State.MenuRect.bottom - g_State.MenuRect.top;
                Track(hWnd, 2, Count, 0, ScreenCy - 5 - Height);
                if (g_State.Found && Height < WorkCy)
                    ok(g_State.MenuRect.bottom == Work.bottom,
                       "the menu window of %d px asked to end 5 px above the screen bottom ends at %ld, work area bottom %ld\n",
                       Height, g_State.MenuRect.bottom, Work.bottom);
                else
                    skip("the menu window was not found\n");
            }
        }
    }

    DestroyWindow(hWnd);
}
