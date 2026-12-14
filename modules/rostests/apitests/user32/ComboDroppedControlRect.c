/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CB_GETDROPPEDCONTROLRECT of the three combo box styles
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * Measured on Windows 10 (32 and 64 bit): the message returns TRUE for the styles simple, drop-down and drop-down list, with
 * the list dropped and not, and gives back the rectangle that starts at the upper left corner of the combo box and is as
 * wide and as high as the size the box was created with.
 */
START_TEST(ComboDroppedControlRect)
{
    static const DWORD styles[3] = { CBS_SIMPLE, CBS_DROPDOWN, CBS_DROPDOWNLIST };
    static const char *names[3] = { "simple", "drop-down", "drop-down list" };
    HWND parent, cb;
    int i, k;

    parent = CreateWindowExW(0, L"STATIC", L"p", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 400, 400, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(parent != NULL, "CreateWindowEx failed: %lu\n", GetLastError());
    if (!parent) return;

    for (i = 0; i < 3; i++)
    {
        cb = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | styles[i], 10, 10, 120, 150, parent, NULL,
                             GetModuleHandleW(NULL), NULL);
        ok(cb != NULL, "%s: CreateWindowEx failed: %lu\n", names[i], GetLastError());
        if (!cb) continue;
        for (k = 0; k < 3; k++)
            SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"item");

        for (k = 0; k < 2; k++)
        {
            RECT r = { 1, 2, 3, 4 }, w;
            LRESULT ret;

            if (k) SendMessageW(cb, CB_SHOWDROPDOWN, TRUE, 0);
            GetWindowRect(cb, &w);
            ret = SendMessageW(cb, CB_GETDROPPEDCONTROLRECT, 0, (LPARAM)&r);
            ok(ret == TRUE, "%s %s: returned %ld\n", names[i], k ? "dropped" : "closed", (long)ret);
            ok(r.left == w.left && r.top == w.top && r.right - r.left == 120 && r.bottom - r.top == 150,
               "%s %s: rect %ld,%ld,%ld,%ld, window %ld,%ld,%ld,%ld\n", names[i], k ? "dropped" : "closed",
               r.left, r.top, r.right, r.bottom, w.left, w.top, w.right, w.bottom);
        }
        SendMessageW(cb, CB_SHOWDROPDOWN, FALSE, 0);
        DestroyWindow(cb);
    }
    DestroyWindow(parent);
}
