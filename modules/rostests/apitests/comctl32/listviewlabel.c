/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Tests for the selected label of a list-view without a text background colour
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "wine/test.h"

#include <windows.h>
#include <commctrl.h>

extern HANDLE _CreateV5ActCtx(void);

#define TEXTBK_SET RGB(200, 20, 200)
#ifndef LVS_EX_TRANSPARENTSHADOWTEXT
#define LVS_EX_TRANSPARENTSHADOWTEXT 0x00800000
#endif
/* A list background of its own: no selection colour of any scheme */
#define LISTBK RGB(10, 200, 30)

static BOOL g_ParentDraws;

static LRESULT CALLBACK ParentProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NOTIFY && ((LPNMHDR)lParam)->code == NM_CUSTOMDRAW && g_ParentDraws &&
        ((LPNMLVCUSTOMDRAW)lParam)->nmcd.dwDrawStage == CDDS_PREPAINT)
    {
        return CDRF_NOTIFYITEMDRAW;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

typedef struct _COUNTS
{
    UINT Highlight, Face, TextBk;
} COUNTS;

static const struct
{
    const char *Name;
    DWORD View;
    DWORD ExStyle;
    INT SubItem;
    BOOL Filled;        /* The label of the selected item has the selection colour */
    BOOL ParentDraws;   /* The parent asks for the custom draw notification of every item */
} Cases[] =
{
    { "icon", LVS_ICON, 0, 0, TRUE },
    { "small icon", LVS_SMALLICON, 0, 0, TRUE },
    { "list", LVS_LIST, 0, 0, TRUE },
    { "report", LVS_REPORT, 0, 0, TRUE },
    { "full row, column 0", LVS_REPORT, LVS_EX_FULLROWSELECT, 0, TRUE },
    { "full row, column 1", LVS_REPORT, LVS_EX_FULLROWSELECT, 1, TRUE },
    { "report, column 1", LVS_REPORT, 0, 1, FALSE },
    { "icon, shadow text", LVS_ICON, LVS_EX_TRANSPARENTSHADOWTEXT, 0, FALSE },
    { "icon, parent draws items", LVS_ICON, 0, 0, FALSE, TRUE },
    { "report, parent draws items", LVS_REPORT, 0, 0, FALSE, TRUE },
};

/* Counts the pixels of the label after the list has painted itself into a memory DC */
static BOOL PaintLabel(HWND hwndLV, INT SubItem, COUNTS *Counts)
{
    RECT rcClient, rcLabel;
    HBITMAP hbm, hbmOld;
    HDC hdc, hdcMem;
    INT x, y;

    ZeroMemory(Counts, sizeof(*Counts));

    rcLabel.left = LVIR_LABEL;
    rcLabel.top = SubItem;
    if (!SendMessageW(hwndLV, SubItem ? LVM_GETSUBITEMRECT : LVM_GETITEMRECT, 0, (LPARAM)&rcLabel))
        return FALSE;
    GetClientRect(hwndLV, &rcClient);

    hdc = GetDC(hwndLV);
    hdcMem = CreateCompatibleDC(hdc);
    hbm = CreateCompatibleBitmap(hdc, rcClient.right, rcClient.bottom);
    hbmOld = SelectObject(hdcMem, hbm);
    SendMessageW(hwndLV, WM_PRINTCLIENT, (WPARAM)hdcMem, PRF_CLIENT | PRF_ERASEBKGND);

    for (y = rcLabel.top; y < rcLabel.bottom; y++)
    {
        for (x = rcLabel.left; x < rcLabel.right; x++)
        {
            COLORREF Color = GetPixel(hdcMem, x, y);
            if (Color == GetSysColor(COLOR_HIGHLIGHT))
                Counts->Highlight++;
            else if (Color == GetSysColor(COLOR_3DFACE))
                Counts->Face++;
            else if (Color == TEXTBK_SET)
                Counts->TextBk++;
        }
    }

    SelectObject(hdcMem, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdcMem);
    ReleaseDC(hwndLV, hdc);
    return TRUE;
}

/* Which of the two selection colours is behind the label */
static void CheckLabel(HWND hwndLV, UINT Index, const char *Version, const char *State, BOOL Highlight, BOOL Face)
{
    COUNTS Counts;

    ok(PaintLabel(hwndLV, Cases[Index].SubItem, &Counts), "%s %s: no label rectangle\n", Version, Cases[Index].Name);
    ok(!Counts.Highlight == !Highlight, "%s %s, %s: %u highlight pixels\n", Version, Cases[Index].Name, State,
       Counts.Highlight);
    ok(!Counts.Face == !Face, "%s %s, %s: %u face pixels\n", Version, Cases[Index].Name, State, Counts.Face);
}

static void TestCase(HWND hwndParent, UINT Index, const char *Version)
{
    WCHAR szText[] = L"Item";
    LVCOLUMNW Column = { 0 };
    LVITEMW Item = { 0 };
    COUNTS Counts;
    HWND hwndLV;
    INT i;

    hwndLV = CreateWindowExW(0, WC_LISTVIEWW, NULL,
                             WS_CHILD | WS_VISIBLE | LVS_SHOWSELALWAYS | Cases[Index].View,
                             0, 0, 280, 280, hwndParent, (HMENU)1, GetModuleHandleW(NULL), NULL);
    ok(hwndLV != NULL, "%s %s: list-view not created\n", Version, Cases[Index].Name);
    if (!hwndLV)
        return;

    if (Cases[Index].View == LVS_REPORT)
    {
        Column.mask = LVCF_WIDTH;
        Column.cx = 120;
        for (i = 0; i < 2; i++)
            SendMessageW(hwndLV, LVM_INSERTCOLUMNW, i, (LPARAM)&Column);
    }
    SendMessageW(hwndLV, LVM_SETEXTENDEDLISTVIEWSTYLE, 0, Cases[Index].ExStyle);
    SendMessageW(hwndLV, LVM_SETBKCOLOR, 0, LISTBK);
    SendMessageW(hwndLV, LVM_SETTEXTBKCOLOR, 0, CLR_NONE);
    g_ParentDraws = Cases[Index].ParentDraws;

    Item.mask = LVIF_TEXT;
    Item.pszText = szText;
    SendMessageW(hwndLV, LVM_INSERTITEMW, 0, (LPARAM)&Item);
    Item.iSubItem = 1;
    SendMessageW(hwndLV, LVM_SETITEMTEXTW, 0, (LPARAM)&Item);

    SetFocus(hwndLV);
    if (GetFocus() != hwndLV)
    {
        ok(0, "%s %s: the list-view did not get the focus\n", Version, Cases[Index].Name);
        DestroyWindow(hwndLV);
        return;
    }

    /* Not selected: nothing is filled behind the label */
    CheckLabel(hwndLV, Index, Version, "not selected", 0, 0);

    /* Selected and focused: the label has the highlight colour behind it */
    Item.stateMask = Item.state = LVIS_SELECTED | LVIS_FOCUSED;
    SendMessageW(hwndLV, LVM_SETITEMSTATE, 0, (LPARAM)&Item);
    CheckLabel(hwndLV, Index, Version, "selected", Cases[Index].Filled, 0);

    /* Without the focus, LVS_SHOWSELALWAYS keeps the selection in the face colour */
    SetFocus(hwndParent);
    CheckLabel(hwndLV, Index, Version, "selected, not focused", 0, Cases[Index].Filled);

    SetWindowLongPtrW(hwndLV, GWL_STYLE, GetWindowLongPtrW(hwndLV, GWL_STYLE) & ~LVS_SHOWSELALWAYS);
    CheckLabel(hwndLV, Index, Version, "selected, not shown", 0, 0);

    /* The same with a text background colour: the highlight colour replaces it */
    SetFocus(hwndLV);
    SendMessageW(hwndLV, LVM_SETTEXTBKCOLOR, 0, TEXTBK_SET);
    ok(PaintLabel(hwndLV, Cases[Index].SubItem, &Counts), "%s %s: no label rectangle\n", Version, Cases[Index].Name);
    if (!Cases[Index].SubItem || (Cases[Index].ExStyle & LVS_EX_FULLROWSELECT))
    {
        ok(Counts.Highlight != 0 && Counts.TextBk == 0,
           "%s %s, selected with a text background: %u highlight, %u set\n",
           Version, Cases[Index].Name, Counts.Highlight, Counts.TextBk);
    }
    else
    {
        ok(Counts.Highlight == 0 && Counts.TextBk != 0,
           "%s %s, selected with a text background: %u highlight, %u set\n",
           Version, Cases[Index].Name, Counts.Highlight, Counts.TextBk);
    }

    DestroyWindow(hwndLV);
}

START_TEST(listviewlabel)
{
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };
    HANDLE hActCtx;
    ULONG_PTR Cookie;
    HWND hwndParent;
    UINT Pass, i;

    InitCommonControlsEx(&icc);

    /* The first pass has the version of the test's manifest, the second one version 5 */
    for (Pass = 0; Pass < 2; Pass++)
    {
        const char *Version = Pass ? "v5" : "v6";

        hActCtx = INVALID_HANDLE_VALUE;
        if (Pass)
        {
            hActCtx = _CreateV5ActCtx();
            if (hActCtx == INVALID_HANDLE_VALUE || !ActivateActCtx(hActCtx, &Cookie))
            {
                skip("No version 5 activation context\n");
                return;
            }
            LoadLibraryW(L"comctl32.dll");
            InitCommonControlsEx(&icc);
        }

        hwndParent = CreateWindowExW(0, L"STATIC", L"listview", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                     0, 0, 300, 320, NULL, NULL, GetModuleHandleW(NULL), NULL);
        ok(hwndParent != NULL, "%s: parent window not created\n", Version);
        if (hwndParent)
        {
            SetWindowLongPtrW(hwndParent, GWLP_WNDPROC, (LONG_PTR)ParentProc);
            SetForegroundWindow(hwndParent);
            for (i = 0; i < ARRAYSIZE(Cases); i++)
                TestCase(hwndParent, i, Version);
            DestroyWindow(hwndParent);
        }

        if (Pass)
        {
            DeactivateActCtx(0, Cookie);
            ReleaseActCtx(hActCtx);
        }
    }
}
