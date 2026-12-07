/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the list-view LVN_ITEMACTIVATE notification sent for the Enter key
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "wine/test.h"

#include <windows.h>
#include <commctrl.h>

#define CANARY 0xA5

static NMITEMACTIVATE g_Activate;
static UINT g_ActivateCount;
static UINT g_ReturnCount;

static LRESULT CALLBACK ParentProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_NOTIFY)
    {
        NMHDR *pnmh = (NMHDR *)lParam;
        if (pnmh->code == LVN_ITEMACTIVATE)
        {
            g_Activate = *(NMITEMACTIVATE *)lParam;
            g_ActivateCount++;
        }
        else if (pnmh->code == NM_RETURN)
        {
            g_ReturnCount++;
        }
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* Fills the stack below the caller with a pattern, so that a header-only notification shows garbage */
static DECLSPEC_NOINLINE void DirtyStack(void)
{
    volatile BYTE Buffer[4096];
    UINT i;
    for (i = 0; i < sizeof(Buffer); i++)
        Buffer[i] = CANARY;
}

/* Sends Enter to the list-view with at most one modifier (VK_SHIFT, VK_CONTROL, VK_MENU) held */
static void PressEnter(HWND hwndLV, BYTE Modifier)
{
    BYTE State[256], Saved[256];

    GetKeyboardState(Saved);
    memcpy(State, Saved, sizeof(State));
    State[VK_SHIFT] = State[VK_CONTROL] = State[VK_MENU] = 0;
    if (Modifier)
        State[Modifier] = 0x80;
    SetKeyboardState(State);

    memset(&g_Activate, 0, sizeof(g_Activate));
    g_ActivateCount = 0;
    g_ReturnCount = 0;
    DirtyStack();
    SendMessageW(hwndLV, WM_KEYDOWN, VK_RETURN, 0x001C0001);

    SetKeyboardState(Saved);
}

#define TYPE_AHEAD_ITEMS    600

static BOOL g_TypeAheadDone;

/* The text of an item is asked from the application, as Explorer does for a folder; every answer takes a moment */
static LRESULT CALLBACK TypeAheadParentProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    static WCHAR szText[32];

    if (uMsg == WM_NOTIFY && ((NMHDR *)lParam)->code == LVN_GETDISPINFOW)
    {
        NMLVDISPINFOW *pdi = (NMLVDISPINFOW *)lParam;

        if (pdi->item.mask & LVIF_TEXT)
        {
            Sleep(1);
            wsprintfW(szText, L"item%03d", pdi->item.iItem);
            pdi->item.pszText = szText;
        }
        return 0;
    }
    if (uMsg == WM_APP)
    {
        g_TypeAheadDone = TRUE;
        return 0;
    }
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

/* Keys typed fast while an earlier search is still running belong to the same search string */
static void TestTypeAhead(HWND hwndParent)
{
    static const WCHAR szTyped[] = L"item590";
    HWND hwndLV;
    LVITEMW item = { 0 };
    MSG msg;
    DWORD dwStart;
    UINT i;
    int iFocus;

    hwndLV = CreateWindowExW(0, WC_LISTVIEWW, NULL, WS_CHILD | WS_VISIBLE | LVS_REPORT,
                             0, 0, 280, 280, hwndParent, (HMENU)2, GetModuleHandleW(NULL), NULL);
    ok(hwndLV != NULL, "type-ahead list-view not created\n");
    if (!hwndLV)
        return;

    {
        LVCOLUMNW col = { LVCF_WIDTH, 0, 200 };
        SendMessageW(hwndLV, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);
    }
    item.mask = LVIF_TEXT;
    item.pszText = LPSTR_TEXTCALLBACKW;
    for (i = 0; i < TYPE_AHEAD_ITEMS; i++)
    {
        item.iItem = i;
        SendMessageW(hwndLV, LVM_INSERTITEMW, 0, (LPARAM)&item);
    }
    item.mask = LVIF_STATE;
    item.iItem = 0;
    item.stateMask = LVIS_FOCUSED | LVIS_SELECTED;
    item.state = LVIS_FOCUSED | LVIS_SELECTED;
    SendMessageW(hwndLV, LVM_SETITEMSTATE, 0, (LPARAM)&item);

    /* all keys are in the queue at once, as typed ahead of a slow search */
    for (i = 0; szTyped[i]; i++)
        PostMessageW(hwndLV, WM_CHAR, szTyped[i], 1);
    g_TypeAheadDone = FALSE;
    PostMessageW(hwndParent, WM_APP, 0, 0);

    dwStart = GetTickCount();
    while (!g_TypeAheadDone && GetTickCount() - dwStart < 60000)
    {
        if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        else
        {
            Sleep(10);
        }
    }
    ok(g_TypeAheadDone, "the typed keys were not processed\n");

    iFocus = (int)SendMessageW(hwndLV, LVM_GETNEXTITEM, (WPARAM)-1, LVNI_FOCUSED);
    ok(iFocus == 590, "typing \"item590\" focused item %d, expected 590\n", iFocus);

    DestroyWindow(hwndLV);
}

START_TEST(listviewv6)
{
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };
    WNDCLASSW wc = { 0 };
    LVITEMW item = { 0 };
    WCHAR szText[] = L"Item";
    HWND hwndParent, hwndLV;
    int i;

    InitCommonControlsEx(&icc);

    wc.lpfnWndProc = ParentProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"ListViewActivateParent";
    RegisterClassW(&wc);

    hwndParent = CreateWindowExW(0, wc.lpszClassName, L"listview", WS_OVERLAPPEDWINDOW,
                                 0, 0, 300, 300, NULL, NULL, wc.hInstance, NULL);
    ok(hwndParent != NULL, "parent window not created\n");
    if (!hwndParent)
        return;

    hwndLV = CreateWindowExW(0, WC_LISTVIEWW, NULL, WS_CHILD | WS_VISIBLE | LVS_REPORT,
                             0, 0, 280, 280, hwndParent, (HMENU)1, wc.hInstance, NULL);
    ok(hwndLV != NULL, "list-view not created\n");
    if (!hwndLV)
    {
        DestroyWindow(hwndParent);
        return;
    }

    {
        LVCOLUMNW col = { LVCF_WIDTH, 0, 200 };
        SendMessageW(hwndLV, LVM_INSERTCOLUMNW, 0, (LPARAM)&col);
    }
    for (i = 0; i < 3; i++)
    {
        item.mask = LVIF_TEXT | LVIF_PARAM;
        item.iItem = i;
        item.pszText = szText;
        item.lParam = 0x1000 + i;
        SendMessageW(hwndLV, LVM_INSERTITEMW, 0, (LPARAM)&item);
    }
    item.stateMask = LVIS_FOCUSED | LVIS_SELECTED;
    item.state = LVIS_FOCUSED | LVIS_SELECTED;
    SendMessageW(hwndLV, LVM_SETITEMSTATE, 1, (LPARAM)&item);

    PressEnter(hwndLV, 0);
    ok(g_ReturnCount == 1, "NM_RETURN count %u\n", g_ReturnCount);
    ok(g_ActivateCount == 1, "LVN_ITEMACTIVATE count %u\n", g_ActivateCount);
    ok(g_Activate.uKeyFlags == 0, "Enter: uKeyFlags 0x%x\n", g_Activate.uKeyFlags);
    ok(g_Activate.iItem == 1, "Enter: iItem %d\n", g_Activate.iItem);
    ok(g_Activate.iSubItem == 0, "Enter: iSubItem %d\n", g_Activate.iSubItem);
    ok(g_Activate.ptAction.x == -1 && g_Activate.ptAction.y == -1, "Enter: ptAction (%ld,%ld)\n",
       g_Activate.ptAction.x, g_Activate.ptAction.y);
    ok(g_Activate.uChanged == 0, "Enter: uChanged 0x%x\n", g_Activate.uChanged);

    PressEnter(hwndLV, VK_SHIFT);
    ok(g_ActivateCount == 1, "Shift+Enter: LVN_ITEMACTIVATE count %u\n", g_ActivateCount);
    ok(g_Activate.uKeyFlags == LVKF_SHIFT, "Shift+Enter: uKeyFlags 0x%x\n", g_Activate.uKeyFlags);

    PressEnter(hwndLV, VK_CONTROL);
    ok(g_ActivateCount == 1, "Ctrl+Enter: LVN_ITEMACTIVATE count %u\n", g_ActivateCount);
    ok(g_Activate.uKeyFlags == LVKF_CONTROL, "Ctrl+Enter: uKeyFlags 0x%x\n", g_Activate.uKeyFlags);

    PressEnter(hwndLV, VK_MENU);
    ok(g_ActivateCount == 1, "Alt+Enter: LVN_ITEMACTIVATE count %u\n", g_ActivateCount);
    ok(g_Activate.uKeyFlags == LVKF_ALT, "Alt+Enter: uKeyFlags 0x%x\n", g_Activate.uKeyFlags);

    DestroyWindow(hwndParent);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    wc.lpfnWndProc = TypeAheadParentProc;
    wc.lpszClassName = L"ListViewTypeAheadParent";
    RegisterClassW(&wc);
    hwndParent = CreateWindowExW(0, wc.lpszClassName, L"listview", WS_OVERLAPPEDWINDOW,
                                 0, 0, 300, 300, NULL, NULL, wc.hInstance, NULL);
    ok(hwndParent != NULL, "type-ahead parent window not created\n");
    if (hwndParent)
    {
        TestTypeAhead(hwndParent);
        DestroyWindow(hwndParent);
    }
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
