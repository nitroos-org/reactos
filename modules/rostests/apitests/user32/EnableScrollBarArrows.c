/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     EnableScrollBar: which arrows of the window scroll bars an ESB_* value disables, and what
 *              GetScrollBarInfo reports for the arrows and the page regions next to them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The values were measured on Windows 10: ESB_DISABLE_LTUP disables the top (left) arrow and the page region next to
 * it, ESB_DISABLE_RTDN the bottom (right) arrow and its page region, in the same way for both bars; a disabled arrow stays
 * disabled until ESB_ENABLE_BOTH; the bar itself is unavailable when both arrows are.
 */

#include "precomp.h"

#define UNA STATE_SYSTEM_UNAVAILABLE
#define NO_ERROR_SET 0xdeadbeef

static LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND make_window(void)
{
    SCROLLINFO si = { sizeof(si), SIF_ALL, 0, 100, 10, 50, 0 };
    HWND hwnd = CreateWindowExW(0, L"EnableScrollBarHost", L"t", WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_HSCROLL | WS_VISIBLE,
                                40, 40, 400, 300, NULL, NULL, GetModuleHandleW(NULL), NULL);

    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
    SetScrollInfo(hwnd, SB_HORZ, &si, TRUE);
    return hwnd;
}

/* the state of the bar itself, of the arrow and the page region on each side (the thumb has none) */
static void check_states(const char *what, HWND hwnd, int bar, const DWORD expect[6])
{
    SCROLLBARINFO sbi = { sizeof(sbi) };
    BOOL ret = GetScrollBarInfo(hwnd, bar == SB_VERT ? OBJID_VSCROLL : OBJID_HSCROLL, &sbi);
    int i;

    ok(ret, "%s: GetScrollBarInfo failed, error %lu\n", what, GetLastError());
    if (!ret)
        return;
    for (i = 0; i < 6; i++)
        ok(sbi.rgstate[i] == expect[i], "%s: state %d is %#lx, expected %#lx\n", what, i, sbi.rgstate[i], expect[i]);
}

static void test_arrows(int bar)
{
    static const struct
    {
        UINT arrows;
        BOOL changes;
        DWORD state[6];
    } steps[] =
    {
        { ESB_ENABLE_BOTH,   FALSE, { 0, 0, 0, 0, 0, 0 } },
        { ESB_DISABLE_LTUP,  TRUE,  { 0, UNA, UNA, 0, 0, 0 } },
        { ESB_DISABLE_RTDN,  TRUE,  { UNA, UNA, UNA, 0, UNA, UNA } },
        { ESB_DISABLE_LTUP,  FALSE, { UNA, UNA, UNA, 0, UNA, UNA } },
        { ESB_ENABLE_BOTH,   TRUE,  { 0, 0, 0, 0, 0, 0 } },
        { ESB_DISABLE_RTDN,  TRUE,  { 0, 0, 0, 0, UNA, UNA } },
        { ESB_DISABLE_BOTH,  TRUE,  { UNA, UNA, UNA, 0, UNA, UNA } },
        { ESB_DISABLE_BOTH,  FALSE, { UNA, UNA, UNA, 0, UNA, UNA } },
        { ESB_ENABLE_BOTH,   TRUE,  { 0, 0, 0, 0, 0, 0 } },
        { ESB_ENABLE_BOTH,   FALSE, { 0, 0, 0, 0, 0, 0 } },
    };
    const char *name = bar == SB_VERT ? "vertical" : "horizontal";
    int other = bar == SB_VERT ? SB_HORZ : SB_VERT;
    static const DWORD none[6] = { 0 };
    HWND hwnd = make_window();
    char what[100];
    BOOL ret;
    int i;

    for (i = 0; i < ARRAY_SIZE(steps); i++)
    {
        SetLastError(NO_ERROR_SET);
        ret = EnableScrollBar(hwnd, bar, steps[i].arrows);
        sprintf(what, "%s bar, step %d (value %u)", name, i, steps[i].arrows);
        ok(ret == steps[i].changes, "%s: returned %d, expected %d\n", what, ret, steps[i].changes);
        ok(GetLastError() == NO_ERROR_SET, "%s: error %lu\n", what, GetLastError());
        check_states(what, hwnd, bar, steps[i].state);
        /* the other bar is not touched */
        check_states(what, hwnd, other, none);
    }
    DestroyWindow(hwnd);
}

static void test_both_bars_and_errors(void)
{
    static const DWORD up[6] = { 0, UNA, UNA, 0, 0, 0 };
    static const DWORD none[6] = { 0 };
    HWND hwnd = make_window();
    DWORD error;
    BOOL ret;

    ret = EnableScrollBar(hwnd, SB_BOTH, ESB_DISABLE_LTUP);
    ok(ret, "SB_BOTH: EnableScrollBar failed, error %lu\n", GetLastError());
    check_states("SB_BOTH, vertical", hwnd, SB_VERT, up);
    check_states("SB_BOTH, horizontal", hwnd, SB_HORZ, up);
    ret = EnableScrollBar(hwnd, SB_BOTH, ESB_ENABLE_BOTH);
    ok(ret, "SB_BOTH: enable failed, error %lu\n", GetLastError());
    check_states("SB_BOTH enabled, vertical", hwnd, SB_VERT, none);
    check_states("SB_BOTH enabled, horizontal", hwnd, SB_HORZ, none);

    SetLastError(NO_ERROR_SET);
    ret = EnableScrollBar(hwnd, 7, ESB_DISABLE_LTUP);
    error = GetLastError();
    ok(!ret && error == ERROR_INVALID_PARAMETER, "invalid bar: ret %d error %lu\n", ret, error);
    SetLastError(NO_ERROR_SET);
    ret = EnableScrollBar((HWND)(ULONG_PTR)0x1234, SB_VERT, ESB_DISABLE_LTUP);
    error = GetLastError();
    ok(!ret && error == ERROR_INVALID_WINDOW_HANDLE, "invalid window: ret %d error %lu\n", ret, error);
    DestroyWindow(hwnd);
}

START_TEST(EnableScrollBarArrows)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = host_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"EnableScrollBarHost";
    RegisterClassW(&wc);
    test_arrows(SB_VERT);
    test_arrows(SB_HORZ);
    test_both_bars_and_errors();
}
