/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Item notifications that a toolbar, a tree view and a ComboBoxEx send to their owner when they are destroyed
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (comctl32 version 5 and 6 behave the same): destroying the control, or only its parent,
 * sends TVN_DELETEITEM once per tree item and CBEN_DELETEITEM once per ComboBoxEx item; the toolbar sends no
 * TBN_DELETINGBUTTON. Once the children are gone, destroying the parent sends nothing more.
 */

#include "wine/test.h"
#include <windows.h>
#include <commctrl.h>

extern HANDLE _CreateV5ActCtx(void);

static int tbdel, tvdel, cbdel, destroyseen;
static LPARAM cbdata[8];
static int cbdatacount;

static LRESULT CALLBACK NotifyProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_DESTROY)
        destroyseen++;
    if (msg == WM_NOTIFY)
    {
        NMHDR *hdr = (NMHDR *)lParam;

        if (hdr->code == TBN_DELETINGBUTTON)
            tbdel++;
        else if (hdr->code == TVN_DELETEITEMW)
            tvdel++;
        else if (hdr->code == CBEN_DELETEITEM)
        {
            NMCOMBOBOXEXW *nm = (NMCOMBOBOXEXW *)lParam;

            if (cbdatacount < ARRAYSIZE(cbdata))
                cbdata[cbdatacount] = nm->ceItem.lParam;
            cbdatacount++;
            cbdel++;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void RunCase(BOOL ChildrenFirst, const char *Version)
{
    HWND parent, tb, tv, cb;
    TBBUTTON buttons[3];
    TVINSERTSTRUCTW tvi = { 0 };
    COMBOBOXEXITEMW item = { 0 };
    int i;

    tbdel = tvdel = cbdel = destroyseen = cbdatacount = 0;
    memset(cbdata, 0, sizeof(cbdata));

    parent = CreateWindowW(L"DestroyNotifyParent", L"p", WS_OVERLAPPEDWINDOW, 0, 0, 300, 300, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
    ok(parent != NULL, "%s: no parent\n", Version);
    tb = CreateWindowExW(0, TOOLBARCLASSNAMEW, NULL, WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, parent, (HMENU)1,
                         GetModuleHandleW(NULL), NULL);
    tv = CreateWindowExW(0, WC_TREEVIEWW, NULL, WS_CHILD | WS_VISIBLE, 0, 30, 100, 100, parent, (HMENU)2,
                         GetModuleHandleW(NULL), NULL);
    cb = CreateWindowExW(0, WC_COMBOBOXEXW, NULL, WS_CHILD | WS_VISIBLE | CBS_DROPDOWN, 0, 150, 100, 100, parent,
                         (HMENU)3, GetModuleHandleW(NULL), NULL);
    ok(tb && tv && cb, "%s: a control was not created\n", Version);

    SendMessageW(tb, TB_BUTTONSTRUCTSIZE, sizeof(TBBUTTON), 0);
    memset(buttons, 0, sizeof(buttons));
    for (i = 0; i < 3; i++)
    {
        buttons[i].fsState = TBSTATE_ENABLED;
        buttons[i].idCommand = i + 1;
        buttons[i].iBitmap = I_IMAGENONE;
    }
    SendMessageW(tb, TB_ADDBUTTONSW, 3, (LPARAM)buttons);

    tvi.hParent = TVI_ROOT;
    tvi.item.mask = TVIF_TEXT;
    tvi.item.pszText = (WCHAR *)L"x";
    for (i = 0; i < 3; i++)
        SendMessageW(tv, TVM_INSERTITEMW, 0, (LPARAM)&tvi);

    item.mask = CBEIF_TEXT | CBEIF_LPARAM;
    item.pszText = (WCHAR *)L"a";
    item.iItem = -1;
    item.lParam = 0x1001;
    ok(SendMessageW(cb, CBEM_INSERTITEMW, 0, (LPARAM)&item) == 0, "%s: first insert failed\n", Version);
    item.lParam = 0x1002;
    ok(SendMessageW(cb, CBEM_INSERTITEMW, 0, (LPARAM)&item) == 1, "%s: second insert failed\n", Version);

    if (ChildrenFirst)
    {
        DestroyWindow(tb);
        DestroyWindow(tv);
        DestroyWindow(cb);
        ok(tbdel == 0, "%s: toolbar sent %d TBN_DELETINGBUTTON at destruction\n", Version, tbdel);
        ok(tvdel == 3, "%s: tree view sent %d TVN_DELETEITEM, expected 3\n", Version, tvdel);
        ok(cbdel == 2, "%s: ComboBoxEx sent %d CBEN_DELETEITEM, expected 2\n", Version, cbdel);
        tbdel = tvdel = cbdel = 0;
    }
    DestroyWindow(parent);
    if (ChildrenFirst)
    {
        ok(tbdel == 0 && tvdel == 0 && cbdel == 0, "%s: parent destruction after the children: %d %d %d\n", Version,
           tbdel, tvdel, cbdel);
    }
    else
    {
        ok(destroyseen == 1, "%s: WM_DESTROY seen %d times\n", Version, destroyseen);
        ok(tbdel == 0, "%s: toolbar sent %d TBN_DELETINGBUTTON at destruction\n", Version, tbdel);
        ok(tvdel == 3, "%s: tree view sent %d TVN_DELETEITEM, expected 3\n", Version, tvdel);
        ok(cbdel == 2, "%s: ComboBoxEx sent %d CBEN_DELETEITEM, expected 2\n", Version, cbdel);
        /* every item exactly once: an owner that frees its data in the notification must not see one twice */
        ok(cbdatacount == 2, "%s: %d notifications with item data\n", Version, cbdatacount);
        ok((cbdata[0] == 0x1001 && cbdata[1] == 0x1002) || (cbdata[0] == 0x1002 && cbdata[1] == 0x1001),
           "%s: item data 0x%Ix 0x%Ix\n", Version, cbdata[0], cbdata[1]);
    }
}

static void RunBoth(const char *Version)
{
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_BAR_CLASSES | ICC_TREEVIEW_CLASSES | ICC_USEREX_CLASSES };

    InitCommonControlsEx(&icc);
    RunCase(FALSE, Version);
    RunCase(TRUE, Version);
}

START_TEST(DestroyNotifications)
{
    WNDCLASSW wc = { 0 };
    HANDLE hV5ActCtx;

    LoadLibraryW(L"comctl32.dll");
    wc.lpfnWndProc = NotifyProc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"DestroyNotifyParent";
    RegisterClassW(&wc);

    RunBoth("v6");

    hV5ActCtx = _CreateV5ActCtx();
    ok(hV5ActCtx != INVALID_HANDLE_VALUE, "CreateActCtxW failed\n");
    if (hV5ActCtx != INVALID_HANDLE_VALUE)
    {
        ULONG_PTR cookie;

        if (ActivateActCtx(hV5ActCtx, &cookie))
        {
            RunBoth("v5");
            DeactivateActCtx(0, cookie);
        }
        ReleaseActCtx(hV5ActCtx);
    }
    UnregisterClassW(L"DestroyNotifyParent", GetModuleHandleW(NULL));
}
