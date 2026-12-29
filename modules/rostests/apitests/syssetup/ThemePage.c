/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     The labels of the style list on the theme page of setup can be read
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include "../../../../dll/win32/syssetup/precomp.h"

/* Execute the production code */
#include "../../../../dll/win32/syssetup/themepage.c"

#define ITEMS 3
#define IDC_LIST 100

static LRESULT CALLBACK ParentProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NOTIFY && ((LPNMHDR)lParam)->idFrom == IDC_LIST && ((LPNMHDR)lParam)->code == NM_CUSTOMDRAW)
        return ThemeListCustomDraw((LPNMLVCUSTOMDRAW)lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static int Distance(COLORREF a, COLORREF b)
{
    return abs(GetRValue(a) - GetRValue(b)) + abs(GetGValue(a) - GetGValue(b)) +
           abs(GetBValue(a) - GetBValue(b));
}

/*
 * The size of a label, and the number of its pixels that have the colour or, when Against is another
 * colour, that are nearer to the colour than to it (smoothed text has few pixels of the exact colour)
 */
static void CountLabel(HWND hList, int iItem, COLORREF Color, COLORREF Against, int *pFound, int *pArea)
{
    COLORREF Pixel;
    RECT rcClient, rc;
    HDC hdcWindow, hdc;
    HBITMAP hbm, hbmOld;
    HBRUSH hbr;
    int x, y;

    *pFound = *pArea = 0;
    GetClientRect(hList, &rcClient);
    hdcWindow = GetDC(hList);
    hdc = CreateCompatibleDC(hdcWindow);
    hbm = CreateCompatibleBitmap(hdcWindow, rcClient.right, rcClient.bottom);
    hbmOld = SelectObject(hdc, hbm);
    /* No system colour: what the list leaves unpainted is not counted */
    hbr = CreateSolidBrush(RGB(255, 0, 254));
    FillRect(hdc, &rcClient, hbr);
    DeleteObject(hbr);
    SendMessageW(hList, WM_PRINTCLIENT, (WPARAM)hdc, PRF_CLIENT);

    rc.left = LVIR_LABEL;
    if (SendMessageW(hList, LVM_GETITEMRECT, iItem, (LPARAM)&rc))
    {
        for (y = rc.top; y < rc.bottom; y++)
        {
            for (x = rc.left; x < rc.right; x++)
            {
                (*pArea)++;
                Pixel = GetPixel(hdc, x, y);
                if (Color == Against ? Pixel == Color : Distance(Pixel, Color) < Distance(Pixel, Against))
                    (*pFound)++;
            }
        }
    }

    SelectObject(hdc, hbmOld);
    DeleteObject(hbm);
    DeleteDC(hdc);
    ReleaseDC(hList, hdcWindow);
}

static void CheckBackground(HWND hList, int iItem, int SysColor, const char *State)
{
    int Found, Area;

    CountLabel(hList, iItem, GetSysColor(SysColor), GetSysColor(SysColor), &Found, &Area);
    ok(Area > 0, "%s item %d: no label\n", State, iItem);
    /* The text takes less than half of a label */
    ok(Found > Area / 2, "%s item %d: %d of %d pixels have the system colour %d\n",
       State, iItem, Found, Area, SysColor);
}

START_TEST(ThemePage)
{
    static const PCWSTR Names[ITEMS] = { L"Classic", L"Lautus", L"A longer name of a style" };
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_LISTVIEW_CLASSES };
    WNDCLASSW wc = { 0 };
    HWND hParent, hList, hOther;
    HIMAGELIST himl;
    HBITMAP hbmImage;
    HDC hdcScreen;
    LVITEMW item = { 0 };
    int i, j, Found, Area;

    InitCommonControlsEx(&icc);
    wc.lpfnWndProc = ParentProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"ThemePageTest";
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    RegisterClassW(&wc);

    hParent = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                            0, 0, 640, 400, NULL, NULL, wc.hInstance, NULL);
    ok(hParent != NULL, "CreateWindowW failed, %lu\n", GetLastError());
    /* The styles of the list on the page */
    hList = CreateWindowW(WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                          LVS_ICON | LVS_SINGLESEL | LVS_SHOWSELALWAYS | LVS_ALIGNLEFT,
                          0, 0, 600, 260, hParent, (HMENU)IDC_LIST, wc.hInstance, NULL);
    ok(hList != NULL, "CreateWindowW failed, %lu\n", GetLastError());
    hOther = CreateWindowW(L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                           0, 270, 50, 20, hParent, NULL, wc.hInstance, NULL);

    hdcScreen = GetDC(NULL);
    hbmImage = CreateCompatibleBitmap(hdcScreen, 180, 163);
    ReleaseDC(NULL, hdcScreen);
    himl = ImageList_Create(180, 163, ILC_COLOR32, ITEMS, 1);
    for (i = 0; i < ITEMS; i++)
        ImageList_Add(himl, hbmImage, NULL);
    DeleteObject(hbmImage);

    for (i = 0; i < ITEMS; i++)
    {
        item.mask = LVIF_TEXT | LVIF_IMAGE;
        item.iItem = item.iImage = i;
        item.pszText = (PWSTR)Names[i];
        SendMessageW(hList, LVM_INSERTITEMW, 0, (LPARAM)&item);
    }
    ListView_SetImageList(hList, himl, LVSIL_NORMAL);
    ThemeListInit(hList);
    ok(ListView_GetBkColor(hList) == CLR_NONE, "The page does not show through the list\n");

    for (i = 0; i < ITEMS; i++)
    {
        ListView_SetItemState(hList, i, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);

        SetFocus(hList);
        ok(GetFocus() == hList, "The list did not get the focus\n");
        CheckBackground(hList, i, COLOR_HIGHLIGHT, "focused");
        CountLabel(hList, i, GetSysColor(COLOR_HIGHLIGHTTEXT), GetSysColor(COLOR_HIGHLIGHT), &Found, &Area);
        ok(Found > 0, "focused item %d: no text in the highlight text colour\n", i);

        for (j = 0; j < ITEMS; j++)
        {
            if (j != i)
                CheckBackground(hList, j, COLOR_BTNFACE, "other");
        }

        /* The selection that has not the focus is on the face colour */
        SetFocus(hOther);
        CheckBackground(hList, i, COLOR_BTNFACE, "selected, list not focused");
        CountLabel(hList, i, GetSysColor(COLOR_BTNTEXT), GetSysColor(COLOR_BTNFACE), &Found, &Area);
        ok(Found > 0, "selected item %d: no text in the button text colour\n", i);
    }

    DestroyWindow(hParent);
    ImageList_Destroy(himl);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}
