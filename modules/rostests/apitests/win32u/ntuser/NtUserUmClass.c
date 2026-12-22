/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Rows for the class calls: the size of the extra bytes of the windows of a class
 */

#include "umrows.h"

static LRESULT CALLBACK
um_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void
row_setclasslong_wndextra(void)
{
    WNDCLASSEXW wc = {0};
    HWND hwnd;
    ATOM atom;

    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = um_proc;
    wc.cbWndExtra = 8;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"UmSclExtra";
    atom = RegisterClassExW(&wc);
    ok(atom != 0, "registration failed %lu\n", GetLastError());
    hwnd = CreateWindowExW(0, L"UmSclExtra", L"x", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindowEx failed %lu\n", GetLastError());
    if (!hwnd)
        return;
    SetLastError(0xdeadbeef);
    SetClassLongW(hwnd, GCL_CBWNDEXTRA, (LONG)0xfffffff0);
    ok(GetClassLongW(hwnd, GCL_CBWNDEXTRA) == 8, "extra size now %lu\n", GetClassLongW(hwnd, GCL_CBWNDEXTRA));
    /* a window made later still has its extra bytes and a usable index */
    ok(SetWindowLongW(hwnd, 4, 0x1234) == 0, "extra bytes\n");
    ok(GetWindowLongW(hwnd, 4) == 0x1234, "extra bytes\n");
    DestroyWindow(hwnd);
    ok(UnregisterClassW(L"UmSclExtra", GetModuleHandleW(NULL)), "UnregisterClass %lu\n", GetLastError());
}

static const UM_ROW rows[] =
{
    { "setclasslong_wndextra", row_setclasslong_wndextra },
};

START_TEST(NtUserUmClass)
{
    um_run_rows("NtUserUmClass", rows, ARRAYSIZE(rows));
}
