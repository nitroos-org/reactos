/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CB_GETDROPPEDCONTROLRECT of the version 6 combo box
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "wine/test.h"

#include <stdio.h>
#include <windows.h>
#include <commctrl.h>

/*
 * Measured on Windows 10 (32 and 64 bit, Common Controls version 6): the message returns TRUE for the styles simple,
 * drop-down and drop-down list, with the list dropped and not. The rectangle starts at the upper left corner of the
 * combo box and is as wide as it. The simple style is as high as the combo box (the size it was created with). The
 * other two styles are as high as the combo box (its edit line) plus the list: the list of the items that are in
 * it (the item height times their number plus the 2 pixels of its border), or, as long as there are no items, the
 * rest of the size the combo box was created with. Added items make the closed list that high too. With CBS_NOINTEGRALHEIGHT
 * the items do not matter: the rectangle is as high as the size the combo box was created or last sized with (the combo
 * box itself keeps its height, a later MoveWindow only gives the size of the dropped rectangle, also without items).
 */
START_TEST(combov6)
{
    static const DWORD styles[3] = { CBS_SIMPLE, CBS_DROPDOWN, CBS_DROPDOWNLIST };
    static const char *names[3] = { "simple", "drop-down", "drop-down list" };
    static const int counts[] = { 0, 1, 3, 6 };
    HWND parent, cb;
    int i, k, c, n;

    LoadLibraryW(L"comctl32.dll"); /* same as statically linking to comctl32 and doing InitCommonControls */

    parent = CreateWindowExW(0, L"STATIC", L"p", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 400, 500, NULL, NULL,
                             GetModuleHandleW(NULL), NULL);
    ok(parent != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (!parent) return;

    for (i = 0; i < 3; i++)
    {
        for (c = 0; c < (int)(sizeof(counts) / sizeof(counts[0])); c++)
        {
            cb = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | styles[i], 10, 10, 120, 150, parent,
                                 NULL, GetModuleHandleW(NULL), NULL);
            ok(cb != NULL, "%s: CreateWindowEx failed: %lu\n", names[i], GetLastError());
            if (!cb) continue;
            for (n = 0; n < counts[c]; n++)
                SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"item");

            for (k = 0; k < 2; k++)
            {
                RECT r = { 1, 2, 3, 4 }, w;
                LRESULT ret;
                int itemh = (int)SendMessageW(cb, CB_GETITEMHEIGHT, 0, 0), high;

                if (k) SendMessageW(cb, CB_SHOWDROPDOWN, TRUE, 0);
                GetWindowRect(cb, &w);
                high = w.bottom - w.top;
                if (i != 0)
                    high = counts[c] ? high + counts[c] * itemh + 2 : 150;
                ret = SendMessageW(cb, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)&r);
                ok(ret == TRUE, "%s %d items %s: returned %ld\n", names[i], counts[c], k ? "dropped" : "closed", (long)ret);
                ok(r.left == w.left && r.top == w.top && r.right - r.left == 120 && r.bottom - r.top == high,
                   "%s %d items %s: rect %ld,%ld,%ld,%ld (height %ld), window %ld,%ld,%ld,%ld, expected height %d\n",
                   names[i], counts[c], k ? "dropped" : "closed", r.left, r.top, r.right, r.bottom, r.bottom - r.top,
                   w.left, w.top, w.right, w.bottom, high);
            }
            SendMessageW(cb, CB_SHOWDROPDOWN, FALSE, 0);
            DestroyWindow(cb);
        }
    }

    /* CBS_NOINTEGRALHEIGHT, and the size given by a later MoveWindow */
    for (i = 1; i < 3; i++)
    {
        static const DWORD noint[2] = { 0, CBS_NOINTEGRALHEIGHT };
        static const int sizes[] = { 150, 100, 200 };
        int ni, sz;

        for (ni = 0; ni < 2; ni++)
        {
            for (c = 0; c < 3; c++)
            {
                static const int cnt[3] = { 0, 3, 20 };

                cb = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | styles[i] | noint[ni], 10, 10, 120,
                                     150, parent, NULL, GetModuleHandleW(NULL), NULL);
                ok(cb != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
                if (!cb) continue;
                for (n = 0; n < cnt[c]; n++)
                    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"item");
                for (sz = 0; sz < 3; sz++)
                {
                    RECT r = { 1, 2, 3, 4 }, w;
                    int itemh = (int)SendMessageW(cb, CB_GETITEMHEIGHT, 0, 0), high;

                    if (sz) MoveWindow(cb, 10, 10, 120, sizes[sz], TRUE);
                    GetWindowRect(cb, &w);
                    high = sizes[sz];
                    if (!noint[ni] && cnt[c])
                        high = w.bottom - w.top + cnt[c] * itemh + 2;
                    ok(SendMessageW(cb, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)&r) == TRUE, "%s\n", names[i]);
                    ok(r.bottom - r.top == high, "%s %s %d items, size %d: height %ld, expected %d\n", names[i],
                       noint[ni] ? "no integral height" : "integral height", cnt[c], sizes[sz], r.bottom - r.top, high);
                    SendMessageW(cb, CB_SHOWDROPDOWN, TRUE, 0);
                    SendMessageW(cb, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)&r);
                    ok(r.bottom - r.top == high, "%s %s %d items, size %d dropped: height %ld, expected %d\n", names[i],
                       noint[ni] ? "no integral height" : "integral height", cnt[c], sizes[sz], r.bottom - r.top, high);
                    if (noint[ni])
                    {
                        /* the list that drops is as high as the rest of the size, or as its items make it if that is less */
                        COMBOBOXINFO ci = { sizeof(ci) };
                        RECT rl;
                        int want = sizes[sz] - (w.bottom - w.top);

                        if (cnt[c] && cnt[c] * itemh + 2 < want)
                            want = cnt[c] * itemh + 2;
                        ok(GetComboBoxInfo(cb, &ci), "GetComboBoxInfo failed\n");
                        GetWindowRect(ci.hwndList, &rl);
                        ok(rl.bottom - rl.top == want, "%s no integral height %d items, size %d: list height %ld, expected %d\n",
                           names[i], cnt[c], sizes[sz], rl.bottom - rl.top, want);
                    }
                    SendMessageW(cb, CB_SHOWDROPDOWN, FALSE, 0);
                }
                DestroyWindow(cb);
            }
        }
    }
    DestroyWindow(parent);
}
