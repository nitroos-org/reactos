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
 * Further measured on Windows 10: only the two low bits of the value say which arrows of the bar get disabled; with
 * SB_HORZ and SB_BOTH the next two bits do the same for the vertical bar (the arrows are only disabled by them, a zero
 * there changes nothing); SB_CTL works on a real scroll bar control only (any other window: FALSE, ERROR_INVALID_PARAMETER),
 * where exactly ESB_DISABLE_BOTH also disables the window and ESB_ENABLE_BOTH enables it again; a flag above SB_BOTH is
 * ERROR_INVALID_PARAMETER; SB_HORZ, SB_VERT and SB_BOTH on a control return TRUE and leave it alone.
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


/* the states of a bar whose top (1) and/or bottom (2) arrow is disabled */
static void bar_states(DWORD out[6], int bits)
{
    out[0] = bits == 3 ? UNA : 0;
    out[1] = out[2] = (bits & 1) ? UNA : 0;
    out[3] = 0;
    out[4] = out[5] = (bits & 2) ? UNA : 0;
}

static void test_high_values(void)
{
    /* flag, value, disabled arrows of the vertical bar, of the horizontal bar */
    static const struct
    {
        int bar;
        UINT arrows;
        int v, h;
    } rows[] =
    {
        { SB_HORZ, 0x4, 1, 0 }, { SB_HORZ, 0x5, 1, 1 }, { SB_HORZ, 0x6, 1, 2 }, { SB_HORZ, 0x7, 1, 3 }, { SB_HORZ, 0x8, 2, 0 },
        { SB_HORZ, 0xc, 3, 0 }, { SB_HORZ, 0xffff, 3, 3 }, { SB_HORZ, 0x10003, 0, 3 }, { SB_HORZ, 0xffffffff, 3, 3 },
        { SB_VERT, 0x4, 0, 0 }, { SB_VERT, 0x5, 1, 0 }, { SB_VERT, 0x6, 2, 0 }, { SB_VERT, 0x7, 3, 0 }, { SB_VERT, 0x8, 0, 0 },
        { SB_VERT, 0xc, 0, 0 }, { SB_VERT, 0xffff, 3, 0 }, { SB_VERT, 0x10003, 3, 0 }, { SB_VERT, 0xffffffff, 3, 0 },
        { SB_BOTH, 0x4, 1, 0 }, { SB_BOTH, 0x5, 1, 1 }, { SB_BOTH, 0x6, 3, 2 }, { SB_BOTH, 0x7, 3, 3 }, { SB_BOTH, 0x8, 2, 0 },
        { SB_BOTH, 0xffff, 3, 3 }, { SB_BOTH, 0x10003, 3, 3 }, { SB_BOTH, 0xffffffff, 3, 3 },
    };
    int i;

    for (i = 0; i < ARRAY_SIZE(rows); i++)
    {
        HWND hwnd = make_window();
        DWORD v[6], h[6];
        char what[100];
        BOOL ret;

        bar_states(v, rows[i].v);
        bar_states(h, rows[i].h);
        SetLastError(NO_ERROR_SET);
        ret = EnableScrollBar(hwnd, rows[i].bar, rows[i].arrows);
        sprintf(what, "bar %d, value %#x", rows[i].bar, rows[i].arrows);
        ok(ret, "%s: returned FALSE, error %lu\n", what, GetLastError());
        ok(GetLastError() == NO_ERROR_SET, "%s: error %lu\n", what, GetLastError());
        check_states(what, hwnd, SB_VERT, v);
        check_states(what, hwnd, SB_HORZ, h);
        DestroyWindow(hwnd);
    }
}

static void check_ctl_states(const char *what, HWND ctl, int bits)
{
    SCROLLBARINFO sbi = { sizeof(sbi) };
    DWORD expect[6];
    BOOL ret = GetScrollBarInfo(ctl, OBJID_CLIENT, &sbi);
    int i;

    bar_states(expect, bits);
    ok(ret, "%s: GetScrollBarInfo failed, error %lu\n", what, GetLastError());
    if (!ret)
        return;
    for (i = 0; i < 6; i++)
        ok(sbi.rgstate[i] == expect[i], "%s: control state %d is %#lx, expected %#lx\n", what, i, sbi.rgstate[i], expect[i]);
}

static HWND make_control(HWND *top, DWORD style)
{
    SCROLLINFO si = { sizeof(si), SIF_ALL, 0, 100, 10, 50, 0 };
    HWND ctl;

    *top = CreateWindowExW(0, L"EnableScrollBarHost", L"t", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 400, 300, NULL, NULL,
                           GetModuleHandleW(NULL), NULL);
    ctl = CreateWindowExW(0, L"ScrollBar", L"", WS_CHILD | WS_VISIBLE | style, 10, 10, (style & SBS_VERT) ? 20 : 150,
                          (style & SBS_VERT) ? 150 : 20, *top, NULL, GetModuleHandleW(NULL), NULL);
    SetScrollInfo(ctl, SB_CTL, &si, TRUE);
    return ctl;
}

static void test_control(DWORD style, const char *name)
{
    /* value, disabled arrows, the window is enabled afterwards */
    static const struct
    {
        UINT arrows;
        int bits;
        BOOL enabled;
    } rows[] =
    {
        { 0x1, 1, TRUE }, { 0x2, 2, TRUE }, { 0x3, 3, FALSE }, { 0x4, 0, TRUE }, { 0x5, 1, TRUE }, { 0x6, 2, TRUE },
        { 0x7, 3, TRUE }, { 0x8, 0, TRUE }, { 0xffff, 3, TRUE }, { 0x10003, 3, TRUE },
    };
    HWND top, ctl;
    char what[100];
    BOOL ret;
    int i;

    for (i = 0; i < ARRAY_SIZE(rows); i++)
    {
        ctl = make_control(&top, style);
        SetLastError(NO_ERROR_SET);
        ret = EnableScrollBar(ctl, SB_CTL, rows[i].arrows);
        sprintf(what, "%s control, SB_CTL value %#x", name, rows[i].arrows);
        ok(ret, "%s: returned FALSE, error %lu\n", what, GetLastError());
        ok(GetLastError() == NO_ERROR_SET, "%s: error %lu\n", what, GetLastError());
        check_ctl_states(what, ctl, rows[i].bits);
        ok(IsWindowEnabled(ctl) == rows[i].enabled, "%s: window enabled is %d\n", what, IsWindowEnabled(ctl));
        DestroyWindow(top);
    }

    ctl = make_control(&top, style);
    ok(!EnableScrollBar(ctl, SB_CTL, ESB_ENABLE_BOTH), "%s control: enabling a fresh control returned TRUE\n", name);
    ok(EnableScrollBar(ctl, SB_CTL, ESB_DISABLE_BOTH), "%s control: disabling failed\n", name);
    ok(!EnableScrollBar(ctl, SB_CTL, ESB_DISABLE_BOTH), "%s control: disabling twice returned TRUE\n", name);
    ok(!IsWindowEnabled(ctl), "%s control: not disabled\n", name);
    ok(!EnableScrollBar(ctl, SB_CTL, ESB_DISABLE_LTUP), "%s control: arrows of a disabled control returned TRUE\n", name);
    check_ctl_states("disabled control", ctl, 3);
    ok(EnableScrollBar(ctl, SB_CTL, ESB_ENABLE_BOTH), "%s control: enabling failed\n", name);
    ok(IsWindowEnabled(ctl), "%s control: not enabled again\n", name);
    check_ctl_states("enabled control", ctl, 0);
    DestroyWindow(top);

    /* the other bar flags return TRUE and leave a control alone */
    for (i = 0; i < 3; i++)
    {
        static const int bars[] = { SB_HORZ, SB_VERT, SB_BOTH };

        ctl = make_control(&top, style);
        SetLastError(NO_ERROR_SET);
        ret = EnableScrollBar(ctl, bars[i], ESB_DISABLE_BOTH);
        sprintf(what, "%s control, bar %d", name, bars[i]);
        ok(ret, "%s: returned FALSE, error %lu\n", what, GetLastError());
        check_ctl_states(what, ctl, 0);
        ok(IsWindowEnabled(ctl), "%s: window disabled\n", what);
        DestroyWindow(top);
    }
}

static void test_not_a_control_and_flags(void)
{
    static const UINT values[] = { 0, 1, 2, 3, 4, 7, 0xffff };
    HWND top = make_window(), plain, ctl, top2;
    HWND windows[3];
    DWORD error;
    BOOL ret;
    int i, j;

    plain = CreateWindowExW(0, L"Static", L"s", WS_CHILD | WS_VISIBLE, 10, 10, 100, 20, top, NULL, GetModuleHandleW(NULL), NULL);
    ctl = make_control(&top2, SBS_VERT);
    windows[0] = top;
    windows[1] = plain;
    windows[2] = ctl;
    /* SB_CTL on a window that is not a scroll bar control; a flag above SB_BOTH (also on a control) */
    for (j = 0; j < 2; j++)
        for (i = 0; i < ARRAY_SIZE(values); i++)
        {
            SetLastError(NO_ERROR_SET);
            ret = EnableScrollBar(windows[j], SB_CTL, values[i]);
            error = GetLastError();
            ok(!ret && error == ERROR_INVALID_PARAMETER, "window %d, SB_CTL value %#x: ret %d error %lu\n", j, values[i], ret, error);
            ok(IsWindowEnabled(windows[j]), "window %d, SB_CTL value %#x: the window was disabled\n", j, values[i]);
        }
    for (j = 0; j < 3; j++)
        for (i = 4; i <= 5; i++)
        {
            SetLastError(NO_ERROR_SET);
            ret = EnableScrollBar(windows[j], i, ESB_DISABLE_BOTH);
            error = GetLastError();
            ok(!ret && error == ERROR_INVALID_PARAMETER, "window %d, flag %d: ret %d error %lu\n", j, i, ret, error);
        }
    ok(IsWindowEnabled(plain), "the plain window was disabled\n");
    DestroyWindow(top2);
    DestroyWindow(top);
}

static HWND make_missing(DWORD style)
{
    SCROLLINFO si = { sizeof(si), SIF_ALL, 0, 100, 10, 50, 0 };
    HWND hwnd = CreateWindowExW(0, L"EnableScrollBarHost", L"t", WS_OVERLAPPEDWINDOW | WS_VISIBLE | style, 40, 40, 400, 300,
                                NULL, NULL, GetModuleHandleW(NULL), NULL);

    if (style & WS_VSCROLL)
        SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
    return hwnd;
}

static void test_missing_bar(void)
{
    static const DWORD none[6] = { 0 };
    DWORD up[6];
    HWND hwnd = make_missing(WS_VSCROLL);
    BOOL ret;

    /* a window without a horizontal bar: the call succeeds, the vertical bar changes only by the high bits */
    ret = EnableScrollBar(hwnd, SB_HORZ, ESB_DISABLE_BOTH);
    ok(ret, "no horizontal bar: SB_HORZ returned FALSE, error %lu\n", GetLastError());
    check_states("no horizontal bar, value 3", hwnd, SB_VERT, none);
    DestroyWindow(hwnd);
    hwnd = make_missing(WS_VSCROLL);
    bar_states(up, 1);
    ret = EnableScrollBar(hwnd, SB_HORZ, 0x4);
    ok(ret, "no horizontal bar: SB_HORZ value 4 returned FALSE, error %lu\n", GetLastError());
    check_states("no horizontal bar, value 4", hwnd, SB_VERT, up);
    DestroyWindow(hwnd);

    /* a window without bars */
    hwnd = make_missing(0);
    ok(EnableScrollBar(hwnd, SB_VERT, ESB_DISABLE_BOTH), "no bars: SB_VERT returned FALSE, error %lu\n", GetLastError());
    DestroyWindow(hwnd);
    hwnd = make_missing(0);
    ok(EnableScrollBar(hwnd, SB_HORZ, ESB_DISABLE_LTUP), "no bars: SB_HORZ returned FALSE, error %lu\n", GetLastError());
    DestroyWindow(hwnd);
    hwnd = make_missing(0);
    ok(EnableScrollBar(hwnd, SB_BOTH, ESB_DISABLE_RTDN), "no bars: SB_BOTH returned FALSE, error %lu\n", GetLastError());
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
    test_high_values();
    test_control(SBS_VERT, "vertical");
    test_control(SBS_HORZ, "horizontal");
    test_not_a_control_and_flags();
    test_missing_bar();
}
