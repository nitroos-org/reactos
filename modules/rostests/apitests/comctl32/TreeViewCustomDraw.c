/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test what a handler of NM_CUSTOMDRAW of a tree view finds at each stage
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "wine/test.h"

#include <windows.h>
#include <commctrl.h>

#define ITEMS 3

static HWND s_hwndTree;
static HFONT s_hFont, s_hWideFont;
static HTREEITEM s_ahItems[ITEMS];
static BOOL s_bSelectFont, s_bColours, s_bCheck;
static LRESULT s_lAnswer;
static INT s_cyItem;
static HGDIOBJ s_hFontBefore;
static UINT s_cPrePaint, s_cPostPaint;

static VOID CheckItem(const NMTVCUSTOMDRAW *pDraw)
{
    HTREEITEM hItem = (HTREEITEM)pDraw->nmcd.dwItemSpec;
    RECT rcWhole, rcText;
    INT i;

    for (i = 0; i < ITEMS && s_ahItems[i] != hItem; i++)
        ;
    ok(i < ITEMS, "Unknown item\n");

    TreeView_GetItemRect(s_hwndTree, hItem, &rcWhole, FALSE);
    TreeView_GetItemRect(s_hwndTree, hItem, &rcText, TRUE);
    ok_int(rcWhole.top, i * s_cyItem);
    ok_int(rcWhole.bottom, (i + 1) * s_cyItem);
    ok_int(rcText.top, i * s_cyItem);
    ok_int(rcText.bottom, (i + 1) * s_cyItem);
    ok_int(pDraw->nmcd.rc.top, i * s_cyItem);
    ok_int(pDraw->nmcd.rc.bottom, (i + 1) * s_cyItem);
}

static LRESULT OnCustomDraw(NMTVCUSTOMDRAW *pDraw)
{
    HDC hdc = pDraw->nmcd.hdc;

    switch (pDraw->nmcd.dwDrawStage)
    {
        case CDDS_PREPAINT:
            s_hFontBefore = GetCurrentObject(hdc, OBJ_FONT);
            return CDRF_NOTIFYITEMDRAW | CDRF_NOTIFYPOSTPAINT;

        case CDDS_ITEMPREPAINT:
            if (s_bCheck)
            {
                s_cPrePaint++;
                CheckItem(pDraw);
                /* The font of the control, but for the last item, which is bold */
                ok((GetCurrentObject(hdc, OBJ_FONT) == s_hFont) == (pDraw->nmcd.dwItemSpec != (DWORD_PTR)s_ahItems[ITEMS - 1]),
                   "Wrong font\n");
            }
            if (s_bSelectFont)
                SelectObject(hdc, s_hWideFont);
            if (s_bColours)
            {
                pDraw->clrText = RGB(0, 0, 200);
                pDraw->clrTextBk = RGB(255, 255, 160);
            }
            return s_lAnswer;

        case CDDS_ITEMPOSTPAINT:
            if (s_bCheck)
            {
                s_cPostPaint++;
                CheckItem(pDraw);
                /* The font of the control for every item, and not the colours of the item */
                ok_ptr(GetCurrentObject(hdc, OBJ_FONT), s_hFont);
                ok_hex(GetTextColor(hdc), RGB(0, 0, 0));
                ok_hex(GetBkColor(hdc), RGB(255, 255, 255));
            }
            return CDRF_DODEFAULT;

        case CDDS_POSTPAINT:
            if (s_bCheck)
                ok_ptr(GetCurrentObject(hdc, OBJ_FONT), s_hFontBefore);
            return CDRF_DODEFAULT;
    }
    return CDRF_DODEFAULT;
}

static LRESULT CALLBACK ParentProc(HWND hwnd, UINT uMsg, WPARAM wParam, LPARAM lParam)
{
    if (uMsg == WM_NOTIFY && ((NMHDR *)lParam)->code == (UINT)NM_CUSTOMDRAW)
        return OnCustomDraw((NMTVCUSTOMDRAW *)lParam);
    return DefWindowProcW(hwnd, uMsg, wParam, lParam);
}

static INT TextWidth(HFONT hFont, PCWSTR pszText)
{
    HDC hdc = GetDC(NULL);
    HGDIOBJ hOld = SelectObject(hdc, hFont);
    SIZE size = { 0 };

    GetTextExtentPoint32W(hdc, pszText, lstrlenW(pszText), &size);
    SelectObject(hdc, hOld);
    ReleaseDC(NULL, hdc);
    return size.cx;
}

static VOID Paint(VOID)
{
    InvalidateRect(s_hwndTree, NULL, TRUE);
    UpdateWindow(s_hwndTree);
}

static VOID TestTree(HWND hwndParent, DWORD dwStyle, INT cyItem, BOOL bSelectFont, LRESULT lAnswer, BOOL bColours)
{
    static WCHAR szText[] = L"My Lovely Collection Mill";
    TVINSERTSTRUCTW Insert = { 0 };
    RECT rc;
    INT i;

    trace("style 0x%lx, height %d, font %d, answer 0x%Ix, colours %d\n", dwStyle, cyItem, bSelectFont, lAnswer, bColours);
    s_bCheck = FALSE;
    s_bSelectFont = bSelectFont;
    s_bColours = bColours;
    s_lAnswer = lAnswer;
    s_hwndTree = CreateWindowExW(0, WC_TREEVIEWW, L"", WS_CHILD | dwStyle, 0, 0, 400, 150, hwndParent, NULL,
                                 GetModuleHandleW(NULL), NULL);
    ok(s_hwndTree != NULL, "No tree view\n");
    SendMessageW(s_hwndTree, WM_SETFONT, (WPARAM)s_hFont, 0);
    SendMessageW(s_hwndTree, TVM_SETITEMHEIGHT, cyItem, 0);
    s_cyItem = (INT)SendMessageW(s_hwndTree, TVM_GETITEMHEIGHT, 0, 0);
    ok_int(s_cyItem, cyItem);

    Insert.hParent = TVI_ROOT;
    Insert.hInsertAfter = TVI_LAST;
    Insert.item.mask = TVIF_TEXT | TVIF_STATE;
    Insert.item.stateMask = TVIS_BOLD;
    Insert.item.pszText = szText;
    for (i = 0; i < ITEMS; i++)
    {
        Insert.item.state = (i == ITEMS - 1) ? TVIS_BOLD : 0;
        s_ahItems[i] = (HTREEITEM)SendMessageW(s_hwndTree, TVM_INSERTITEMW, 0, (LPARAM)&Insert);
    }
    ShowWindow(s_hwndTree, SW_SHOWNOACTIVATE);
    Paint();

    s_cPrePaint = s_cPostPaint = 0;
    s_bCheck = TRUE;
    Paint();
    s_bCheck = FALSE;
    ok_int(s_cPrePaint, ITEMS);
    ok_int(s_cPostPaint, ITEMS);

    /* The text is as wide as in the font the handler selected, with or without CDRF_NEWFONT */
    SetRectEmpty(&rc);
    TreeView_GetItemRect(s_hwndTree, s_ahItems[0], &rc, TRUE);
    ok_int(rc.right - rc.left, TextWidth(bSelectFont ? s_hWideFont : s_hFont, szText) + 4);

    DestroyWindow(s_hwndTree);
}

START_TEST(treeviewcustomdraw)
{
    INITCOMMONCONTROLSEX Icc = { sizeof(Icc), ICC_TREEVIEW_CLASSES };
    WNDCLASSW wc = { 0 };
    HWND hwndParent;

    InitCommonControlsEx(&Icc);
    wc.lpfnWndProc = ParentProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"TreeViewCustomDraw";
    RegisterClassW(&wc);
    s_hFont = CreateFontW(-11, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, L"Tahoma");
    s_hWideFont = CreateFontW(-13, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, NONANTIALIASED_QUALITY, 0, L"Tahoma");
    hwndParent = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, wc.lpszClassName, NULL, WS_POPUP | WS_VISIBLE,
                                 50, 50, 420, 170, NULL, NULL, wc.hInstance, NULL);
    ok(hwndParent != NULL, "No window\n");

    TestTree(hwndParent, 0, 16, FALSE, CDRF_NOTIFYPOSTPAINT, FALSE);
    TestTree(hwndParent, 0, 20, FALSE, CDRF_NOTIFYPOSTPAINT, FALSE);
    TestTree(hwndParent, TVS_NONEVENHEIGHT, 19, FALSE, CDRF_NOTIFYPOSTPAINT, FALSE);
    TestTree(hwndParent, TVS_FULLROWSELECT, 20, FALSE, CDRF_NOTIFYPOSTPAINT, FALSE);
    TestTree(hwndParent, 0, 20, FALSE, CDRF_NOTIFYPOSTPAINT, TRUE);
    TestTree(hwndParent, 0, 20, TRUE, CDRF_NOTIFYPOSTPAINT | CDRF_NEWFONT, FALSE);
    TestTree(hwndParent, 0, 20, TRUE, CDRF_NOTIFYPOSTPAINT, FALSE);

    DestroyWindow(hwndParent);
    DeleteObject(s_hWideFont);
    DeleteObject(s_hFont);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
