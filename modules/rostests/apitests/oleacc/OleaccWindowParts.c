/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     The elements of the parts of the window object of oleacc: title bar buttons, scroll bar elements,
 *              menu bar items and the system menu item
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values were measured on Windows 10. The geometry depends on the theme, so the rows check relations
 * (inside the part, in order, next to each other, the point in the middle hits the element), not numbers.
 */

#define COBJMACROS
#include <apitest.h>
#include <windows.h>
#include <stdio.h>
#include <oleacc.h>
#include <oleauto.h>

#define INV STATE_SYSTEM_INVISIBLE
#define UNA STATE_SYSTEM_UNAVAILABLE

static UINT got_msg;
static WPARAM got_wp;

static LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    /* what a default action sends is recorded and not acted on */
    if (msg == WM_SYSCOMMAND || msg == WM_VSCROLL || msg == WM_HSCROLL)
    {
        got_msg = msg;
        got_wp = msg == WM_SYSCOMMAND ? (wp & 0xfff0) : LOWORD(wp);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void pump(void)
{
    MSG msg;
    int i;

    for (i = 0; i < 10; i++)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
        Sleep(10);
    }
}

static HWND make_top(const WCHAR *title, DWORD style, DWORD ex, HMENU menu)
{
    HWND hwnd = CreateWindowExW(ex, L"OleaccWindowPartsHost", title, style | WS_VISIBLE, 40, 40, 400, 300,
                                NULL, menu, GetModuleHandleW(NULL), NULL);
    pump();
    return hwnd;
}

static VARIANT child_id(LONG id)
{
    VARIANT v;
    VariantInit(&v);
    V_VT(&v) = VT_I4;
    V_I4(&v) = id;
    return v;
}

static IAccessible *get_part(HWND hwnd, DWORD objid)
{
    IAccessible *acc = NULL;
    HRESULT hr = AccessibleObjectFromWindow(hwnd, objid, &IID_IAccessible, (void **)&acc);

    ok(hr == S_OK && acc, "object %#lx of %p: hr %#lx\n", objid, hwnd, hr);
    return hr == S_OK ? acc : NULL;
}

static BOOL loc(IAccessible *acc, LONG id, RECT *rc)
{
    LONG x = -1, y = -1, w = -1, h = -1;
    HRESULT hr = IAccessible_accLocation(acc, &x, &y, &w, &h, child_id(id));

    if (hr != S_OK)
    {
        ok(hr == S_FALSE, "location of %ld: hr %#lx\n", id, hr);
        SetRectEmpty(rc);
        return FALSE;
    }
    SetRect(rc, x, y, x + w, y + h);
    ok(w > 0 && h > 0, "location of %ld: %ldx%ld\n", id, w, h);
    return TRUE;
}

static void str_is(const char *what, LONG id, HRESULT hr, BSTR str, const WCHAR *expect)
{
    if (expect)
        ok(hr == S_OK && str && !wcscmp(str, expect), "%s %ld: hr %#lx string %s, expected %s\n", what, id, hr,
           wine_dbgstr_w(str), wine_dbgstr_w(expect));
    else
        ok(hr == S_FALSE && !str, "%s %ld: expected no string, hr %#lx string %s\n", what, id, hr, wine_dbgstr_w(str));
    SysFreeString(str);
}

struct el
{
    const WCHAR *name;
    const WCHAR *desc;
    LONG role;
    LONG state;
    const WCHAR *action;    /* NULL: no default action */
    const WCHAR *shortcut;
    HRESULT value_hr;
};

static void check_el(const char *what, IAccessible *acc, LONG id, const struct el *x)
{
    VARIANT v, cid = child_id(id);
    IDispatch *disp = (IDispatch *)1;
    BSTR str;
    HRESULT hr;
    RECT rc;
    BOOL there;

    str = NULL; hr = IAccessible_get_accName(acc, cid, &str);
    str_is(what, id, hr, str, x->name);
    str = (BSTR)1; hr = IAccessible_get_accValue(acc, cid, &str);
    ok(hr == x->value_hr && !str, "%s %ld: value hr %#lx\n", what, id, hr);
    str = NULL; hr = IAccessible_get_accDescription(acc, cid, &str);
    str_is(what, id, hr, str, x->desc);
    str = NULL; hr = IAccessible_get_accHelp(acc, cid, &str);
    str_is(what, id, hr, str, NULL);
    str = NULL; hr = IAccessible_get_accKeyboardShortcut(acc, cid, &str);
    str_is(what, id, hr, str, x->shortcut);
    str = NULL; hr = IAccessible_get_accDefaultAction(acc, cid, &str);
    if (x->action)
        str_is(what, id, hr, str, x->action);
    else
    {
        ok(hr == DISP_E_MEMBERNOTFOUND && !str, "%s %ld: default action hr %#lx\n", what, id, hr);
        SysFreeString(str);
    }
    VariantInit(&v);
    hr = IAccessible_get_accRole(acc, cid, &v);
    ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == x->role, "%s %ld: role hr %#lx %ld, expected %ld\n", what, id,
       hr, V_VT(&v) == VT_I4 ? V_I4(&v) : -1, x->role);
    VariantInit(&v);
    hr = IAccessible_get_accState(acc, cid, &v);
    ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == x->state, "%s %ld: state hr %#lx %#lx, expected %#lx\n", what, id,
       hr, V_VT(&v) == VT_I4 ? V_I4(&v) : -1, x->state);
    there = loc(acc, id, &rc);
    ok(there == !(x->state & INV), "%s %ld: location present %d, state %#lx\n", what, id, there, x->state);
    hr = IAccessible_get_accChild(acc, cid, &disp);
    ok(hr == S_FALSE && !disp, "%s %ld: accChild hr %#lx\n", what, id, hr);
    if (disp && disp != (IDispatch *)1) IDispatch_Release(disp);
}

/* the id that a navigation gives, 0 for none */
static LONG nav(IAccessible *acc, LONG dir, LONG from)
{
    VARIANT v;
    HRESULT hr;

    VariantInit(&v);
    hr = IAccessible_accNavigate(acc, dir, child_id(from), &v);
    if (hr == S_OK && V_VT(&v) == VT_I4)
        return V_I4(&v);
    ok(hr == S_FALSE && V_VT(&v) == VT_EMPTY, "navigation %ld from %ld: hr %#lx vt %d\n", dir, from, hr, V_VT(&v));
    return 0;
}

static void check_nav_table(const char *what, IAccessible *acc, BOOL horizontal, const LONG next[6], const LONG prev[6],
                            LONG first, LONG last)
{
    LONG i;

    for (i = 1; i <= 5; i++)
    {
        LONG n = nav(acc, NAVDIR_NEXT, i), p = nav(acc, NAVDIR_PREVIOUS, i);
        LONG a = nav(acc, horizontal ? NAVDIR_RIGHT : NAVDIR_DOWN, i), b = nav(acc, horizontal ? NAVDIR_LEFT : NAVDIR_UP, i);
        LONG c = nav(acc, horizontal ? NAVDIR_DOWN : NAVDIR_RIGHT, i), d = nav(acc, horizontal ? NAVDIR_UP : NAVDIR_LEFT, i);

        ok(n == next[i], "%s: next of %ld is %ld, expected %ld\n", what, i, n, next[i]);
        ok(p == prev[i], "%s: previous of %ld is %ld, expected %ld\n", what, i, p, prev[i]);
        ok(a == next[i] && b == prev[i], "%s: after/before of %ld are %ld %ld\n", what, i, a, b);
        ok(!c && !d, "%s: the other axis of %ld gives %ld %ld\n", what, i, c, d);
    }
    {
        VARIANT v, self = child_id(CHILDID_SELF);
        HRESULT hr;

        VariantInit(&v);
        hr = IAccessible_accNavigate(acc, NAVDIR_FIRSTCHILD, self, &v);
        ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == first, "%s: first child hr %#lx %ld, expected %ld\n", what, hr,
           V_VT(&v) == VT_I4 ? V_I4(&v) : -1, first);
        VariantInit(&v);
        hr = IAccessible_accNavigate(acc, NAVDIR_LASTCHILD, self, &v);
        ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == last, "%s: last child hr %#lx %ld, expected %ld\n", what, hr,
           V_VT(&v) == VT_I4 ? V_I4(&v) : -1, last);
    }
}

static void check_count(const char *what, IAccessible *acc, LONG expect)
{
    LONG count = -1;
    BSTR str = NULL;
    HRESULT hr = IAccessible_get_accChildCount(acc, &count);

    ok(hr == S_OK && count == expect, "%s: child count hr %#lx %ld, expected %ld\n", what, hr, count, expect);
    hr = IAccessible_get_accName(acc, child_id(expect + 1), &str);
    ok(hr == E_INVALIDARG && !str, "%s: name of the child after the last: hr %#lx\n", what, hr);
    SysFreeString(str);
}

static void check_hit(const char *what, IAccessible *acc, LONG id)
{
    RECT rc;
    VARIANT v;
    HRESULT hr;

    if (!loc(acc, id, &rc))
        return;
    VariantInit(&v);
    hr = IAccessible_accHitTest(acc, (rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2, &v);
    ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == id, "%s: hit test in the middle of %ld: hr %#lx %ld\n", what, id,
       hr, V_VT(&v) == VT_I4 ? V_I4(&v) : -1);
}

static void check_action(const char *what, IAccessible *acc, LONG id, HRESULT expect, UINT msg, WPARAM wp)
{
    HRESULT hr;

    got_msg = 0;
    got_wp = 0;
    hr = IAccessible_accDoDefaultAction(acc, child_id(id));
    pump();
    ok(hr == expect, "%s %ld: default action hr %#lx, expected %#lx\n", what, id, hr, expect);
    ok(got_msg == msg && (!msg || got_wp == wp), "%s %ld: message %#x %#Ix, expected %#x %#Ix\n", what, id, got_msg, got_wp, msg, wp);
}

static const WCHAR press[] = L"Press";
#define BTN(n, d, s) { n, d, ROLE_SYSTEM_PUSHBUTTON, s, press, NULL, S_FALSE }
#define SBTN(n, d, s) { n, d, ROLE_SYSTEM_PUSHBUTTON, s, press, NULL, DISP_E_MEMBERNOTFOUND }

static void title_elems(const char *what, HWND hwnd, const LONG state[6], const LONG next[6], const LONG prev[6],
                        LONG first, LONG last, const WCHAR *min_name, const WCHAR *max_name, BOOL geometry)
{
    struct el e[6] =
    {
        { 0 },
        { L"IME", L"Brings up the keyboard when pressed", ROLE_SYSTEM_PUSHBUTTON, 0, NULL, NULL, S_FALSE },
        BTN(L"Minimize", L"Moves the window out of the way", 0),
        BTN(L"Maximize", L"Makes the window full screen", 0),
        BTN(L"Context help", L"Enters or leaves context sensitive help mode", 0),
        BTN(L"Close", L"Closes the window", 0),
    };
    static const WCHAR restore_desc[] = L"Puts a minimized or maximized window back to normal";
    IAccessible *acc = get_part(hwnd, OBJID_TITLEBAR);
    RECT bar = { 0 }, win, prev_rc = { 0 }, rc;
    LONG i;
    BOOL have_prev = FALSE;

    if (!acc)
        return;
    if (min_name) { e[2].name = min_name; e[2].desc = restore_desc; }
    if (max_name) { e[3].name = max_name; if (!wcscmp(max_name, L"Restore")) e[3].desc = restore_desc; }
    for (i = 1; i <= 5; i++)
        e[i].state = state[i];
    check_count(what, acc, 5);
    for (i = 1; i <= 5; i++)
        check_el(what, acc, i, &e[i]);
    check_nav_table(what, acc, TRUE, next, prev, first, last);
    if (geometry)
    {
        /* the visible buttons lie inside the title bar, in order, without overlapping */
        loc(acc, CHILDID_SELF, &bar);
        GetWindowRect(hwnd, &win);
        for (i = 1; i <= 5; i++)
        {
            if (!loc(acc, i, &rc))
                continue;
            /* the buttons reach a little beyond the title bar part (Windows: one pixel to the right, two above), so they
               are compared with the window and with the left end of the bar */
            ok(rc.left >= bar.left && rc.right <= win.right && rc.top >= win.top && rc.bottom <= bar.bottom,
               "%s: button %ld %s is not inside the title bar %s\n", what, i, wine_dbgstr_rect(&rc), wine_dbgstr_rect(&bar));
            ok(!have_prev || rc.left >= prev_rc.right, "%s: button %ld %s overlaps the one before %s\n", what, i,
               wine_dbgstr_rect(&rc), wine_dbgstr_rect(&prev_rc));
            prev_rc = rc;
            have_prev = TRUE;
            check_hit(what, acc, i);
        }
    }
    IAccessible_Release(acc);
}

static void check_sysmenu_part(const char *what, HWND hwnd);

static void test_title_bar(void)
{
    static const LONG s_full[6] = { 0, INV, 0, 0, INV, 0 }, n_full[6] = { 0, 2, 3, 5, 5, 0 }, p_full[6] = { 0, 0, 0, 2, 3, 3 };
    static const LONG s_min[6] = { 0, INV, 0, UNA, INV, 0 }, n_min[6] = { 0, 2, 3, 5, 5, 0 }, p_min[6] = { 0, 0, 0, 2, 3, 3 };
    static const LONG s_none[6] = { 0, INV, INV, INV, INV, 0 }, n_none[6] = { 0, 5, 5, 5, 5, 0 }, p_none[6] = { 0 };
    static const LONG s_help[6] = { 0, INV, INV, INV, 0, 0 }, n_help[6] = { 0, 4, 4, 4, 5, 0 }, p_help[6] = { 0, 0, 0, 0, 0, 4 };
    static const LONG s_popup[6] = { 0, INV, INV, INV, INV, INV }, n_popup[6] = { 0, 2, 3, 4, 5, 0 }, p_popup[6] = { 0, 0, 1, 2, 3, 4 };
    IAccessible *acc;
    HWND hwnd;
    HMENU menu;

    /* the neighbour is the nearest element that is there; when none is there, the plain neighbour */
    menu = CreateMenu();
    hwnd = make_top(L"full", WS_OVERLAPPEDWINDOW, 0, menu);
    title_elems("window with all boxes", hwnd, s_full, n_full, p_full, 2, 5, NULL, NULL, TRUE);

    acc = get_part(hwnd, OBJID_TITLEBAR);
    if (acc)
    {
        /* the buttons that are there send the system commands; the one that is not there and IME do nothing */
        check_action("title bar", acc, 1, DISP_E_MEMBERNOTFOUND, 0, 0);
        check_action("title bar", acc, 2, S_OK, WM_SYSCOMMAND, SC_MINIMIZE);
        check_action("title bar", acc, 3, S_OK, WM_SYSCOMMAND, SC_MAXIMIZE);
        check_action("title bar", acc, 4, S_FALSE, 0, 0);
        check_action("title bar", acc, 5, S_OK, WM_SYSCOMMAND, SC_CLOSE);
        IAccessible_Release(acc);
    }
    DestroyWindow(hwnd);

    hwnd = make_top(L"minimize box", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, 0, NULL);
    title_elems("window with only the minimize box", hwnd, s_min, n_min, p_min, 2, 5, NULL, NULL, TRUE);
    DestroyWindow(hwnd);

    hwnd = make_top(L"no boxes", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, 0, NULL);
    title_elems("window without boxes", hwnd, s_none, n_none, p_none, 5, 5, NULL, NULL, TRUE);
    DestroyWindow(hwnd);

    hwnd = make_top(L"help", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, WS_EX_CONTEXTHELP, NULL);
    title_elems("window with the help button", hwnd, s_help, n_help, p_help, 4, 5, NULL, NULL, TRUE);
    DestroyWindow(hwnd);

    hwnd = make_top(L"tool", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, WS_EX_TOOLWINDOW, NULL);
    title_elems("tool window", hwnd, s_none, n_none, p_none, 5, 5, NULL, NULL, FALSE);
    DestroyWindow(hwnd);

    hwnd = make_top(L"popup", WS_POPUP | WS_BORDER, 0, NULL);
    title_elems("popup without a title bar", hwnd, s_popup, n_popup, p_popup, 1, 5, NULL, NULL, FALSE);
    DestroyWindow(hwnd);

    /* the button that restores is named by what it does */
    hwnd = make_top(L"maximized", WS_OVERLAPPEDWINDOW | WS_MAXIMIZE, 0, NULL);
    title_elems("maximized window", hwnd, s_full, n_full, p_full, 2, 5, NULL, L"Restore", FALSE);
    acc = get_part(hwnd, OBJID_TITLEBAR);
    if (acc)
    {
        check_action("maximized window", acc, 3, S_OK, WM_SYSCOMMAND, SC_RESTORE);
        IAccessible_Release(acc);
    }
    DestroyWindow(hwnd);

    hwnd = make_top(L"minimized", WS_OVERLAPPEDWINDOW | WS_MINIMIZE, 0, NULL);
    title_elems("minimized window", hwnd, s_full, n_full, p_full, 2, 5, L"Restore", NULL, FALSE);
    acc = get_part(hwnd, OBJID_TITLEBAR);
    if (acc)
    {
        check_action("minimized window", acc, 2, S_OK, WM_SYSCOMMAND, SC_RESTORE);
        IAccessible_Release(acc);
    }
    /* a window that is minimized when it is created has no system menu object until it is asked for one: the question creates it */
    check_sysmenu_part("minimized window", hwnd);
    DestroyWindow(hwnd);
}

struct scroll_case
{
    const char *what;
    LONG state[6];
    LONG next[6];
    LONG prev[6];
};

static void check_scroll(const char *what, HWND hwnd, BOOL vert, BOOL gapless, const LONG state[6], const LONG next[6], const LONG prev[6])
{
    static const WCHAR *const vnames[] = { NULL, L"Line up", L"Page up", L"Position", L"Page down", L"Line down" };
    static const WCHAR *const hnames[] = { NULL, L"Column left", L"Page left", L"Position", L"Page right", L"Column right" };
    static const WCHAR *const vdescs[] = { NULL, L"Moves the vertical position up one line", L"Moves the vertical position up a couple of lines",
        L"Indicates the current vertical position, and can be dragged to change it directly",
        L"Moves the vertical position down a couple of lines", L"Moves the vertical position down one line" };
    static const WCHAR *const hdescs[] = { NULL, L"Moves the horizontal position left one column", L"Moves the horizontal position left a couple of columns",
        L"Indicates the current horizontal position, and can be dragged to change it directly",
        L"Moves the horizontal position right a couple of columns", L"Moves the horizontal position right one column" };
    IAccessible *acc = get_part(hwnd, vert ? OBJID_VSCROLL : OBJID_HSCROLL);
    RECT bar, rc, prev_rc = { 0 };
    BOOL have_prev = FALSE;
    LONG i, first = 0, last = 0, any = 0;

    if (!acc)
        return;
    check_count(what, acc, 5);
    for (i = 1; i <= 5; i++)
    {
        struct el e = { vert ? vnames[i] : hnames[i], vert ? vdescs[i] : hdescs[i], i == 3 ? ROLE_SYSTEM_INDICATOR : ROLE_SYSTEM_PUSHBUTTON,
                        state[i], i == 3 ? NULL : press, NULL, DISP_E_MEMBERNOTFOUND };

        check_el(what, acc, i, &e);
        if (!(state[i] & INV))
            any++;
    }
    first = 1; last = 5;
    if (any)
    {
        for (first = 1; (state[first] & INV); first++) {}
        for (last = 5; (state[last] & INV); last--) {}
    }
    check_nav_table(what, acc, !vert, next, prev, first, last);
    if (any)
    {
        /* the visible elements fill the bar from one end to the other without a gap */
        loc(acc, CHILDID_SELF, &bar);
        for (i = 1; i <= 5; i++)
        {
            if (!loc(acc, i, &rc))
                continue;
            ok(rc.left >= bar.left && rc.right <= bar.right && rc.top >= bar.top && rc.bottom <= bar.bottom,
               "%s: element %ld %s is not inside the scroll bar %s\n", what, i, wine_dbgstr_rect(&rc), wine_dbgstr_rect(&bar));
            if (have_prev && gapless)
                ok(vert ? rc.top == prev_rc.bottom : rc.left == prev_rc.right, "%s: element %ld %s does not follow %s\n", what, i,
                   wine_dbgstr_rect(&rc), wine_dbgstr_rect(&prev_rc));
            else if (!have_prev)
                ok(vert ? rc.top == bar.top : rc.left == bar.left, "%s: element %ld %s does not start the bar %s\n", what, i,
                   wine_dbgstr_rect(&rc), wine_dbgstr_rect(&bar));
            prev_rc = rc;
            have_prev = TRUE;
            check_hit(what, acc, i);
        }
        ok(vert ? prev_rc.bottom == bar.bottom : prev_rc.right == bar.right, "%s: the last element %s does not end the bar %s\n",
           what, wine_dbgstr_rect(&prev_rc), wine_dbgstr_rect(&bar));
    }
    IAccessible_Release(acc);
}

static void test_scroll_bars(void)
{
    static const LONG s_top[6] = { 0, 0, INV, 0, 0, 0 }, n_top[6] = { 0, 3, 3, 4, 5, 0 }, p_top[6] = { 0, 0, 1, 1, 3, 4 };
    static const LONG s_all[6] = { 0, 0, 0, 0, 0, 0 }, n_all[6] = { 0, 2, 3, 4, 5, 0 }, p_all[6] = { 0, 0, 1, 2, 3, 4 };
    static const LONG s_dis[6] = { 0, UNA, INV | UNA, INV | UNA, INV | UNA, UNA }, n_dis[6] = { 0, 5, 5, 5, 5, 0 }, p_dis[6] = { 0, 0, 1, 1, 1, 1 };
    static const LONG s_nothing[6] = { 0, INV, INV, INV, INV, INV };
    SCROLLINFO si = { sizeof(si), SIF_ALL, 0, 100, 10, 0, 0 };
    IAccessible *acc;
    HWND hwnd;
    LONG i;
    struct { LONG id; UINT msg; WPARAM code; } actions[] =
        { { 1, WM_VSCROLL, SB_LINEUP }, { 2, WM_VSCROLL, SB_PAGEUP }, { 4, WM_VSCROLL, SB_PAGEDOWN }, { 5, WM_VSCROLL, SB_LINEDOWN } };

    hwnd = make_top(L"scroll", WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_HSCROLL, 0, NULL);
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
    SetScrollInfo(hwnd, SB_HORZ, &si, TRUE);
    check_scroll("vertical scroll bar, thumb at the top", hwnd, TRUE, TRUE, s_top, n_top, p_top);
    check_scroll("horizontal scroll bar, thumb at the left", hwnd, FALSE, TRUE, s_top, n_top, p_top);

    acc = get_part(hwnd, OBJID_VSCROLL);
    if (acc)
    {
        for (i = 0; i < 4; i++)
            check_action("vertical scroll bar", acc, actions[i].id, S_OK, actions[i].msg, actions[i].code);
        check_action("vertical scroll bar", acc, 3, DISP_E_MEMBERNOTFOUND, 0, 0);
        IAccessible_Release(acc);
    }
    acc = get_part(hwnd, OBJID_HSCROLL);
    if (acc)
    {
        check_action("horizontal scroll bar", acc, 1, S_OK, WM_HSCROLL, SB_LINEUP);
        check_action("horizontal scroll bar", acc, 2, S_OK, WM_HSCROLL, SB_PAGEUP);
        check_action("horizontal scroll bar", acc, 4, S_OK, WM_HSCROLL, SB_PAGEDOWN);
        check_action("horizontal scroll bar", acc, 5, S_OK, WM_HSCROLL, SB_LINEDOWN);
        IAccessible_Release(acc);
    }

    si.nPos = 50;
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
    check_scroll("vertical scroll bar, thumb in the middle", hwnd, TRUE, TRUE, s_all, n_all, p_all);
    si.nPos = 90;
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
    check_scroll("vertical scroll bar, thumb at the bottom", hwnd, TRUE, TRUE, s_all, n_all, p_all);

    EnableScrollBar(hwnd, SB_VERT, ESB_DISABLE_BOTH);
    check_scroll("vertical scroll bar, disabled", hwnd, TRUE, FALSE, s_dis, n_dis, p_dis);
    EnableScrollBar(hwnd, SB_VERT, ESB_ENABLE_BOTH);

    si.nMin = 0; si.nMax = 5; si.nPage = 10; si.nPos = 0;
    SetScrollInfo(hwnd, SB_VERT, &si, TRUE);
    check_scroll("vertical scroll bar, nothing to scroll", hwnd, TRUE, FALSE, s_nothing, n_all, p_all);
    DestroyWindow(hwnd);

    /* a window without the scroll bar still has the elements, none of them there */
    hwnd = make_top(L"popup", WS_POPUP | WS_BORDER, 0, NULL);
    check_scroll("absent vertical scroll bar", hwnd, TRUE, FALSE, s_nothing, n_all, p_all);
    DestroyWindow(hwnd);
}

static void check_sysmenu_part(const char *what, HWND hwnd)
{
    IAccessible *acc;
    VARIANT v;
    HRESULT hr;

    acc = get_part(hwnd, OBJID_SYSMENU);
    if (acc)
    {
        struct el e = { L"System", NULL, ROLE_SYSTEM_MENUITEM, STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_HASPOPUP, NULL, L"Alt+Space", S_FALSE };
        LONG count = -1;
        BSTR str = NULL;
        IDispatch *disp = (IDispatch *)1;
        RECT rc;

        hr = IAccessible_get_accChildCount(acc, &count);
        ok(hr == S_OK && count == 1, "%s: system menu: child count hr %#lx %ld\n", what, hr, count);
        hr = IAccessible_get_accName(acc, child_id(2), &str);
        ok(hr == E_INVALIDARG && !str, "%s: system menu: name of the second child hr %#lx\n", what, hr);
        SysFreeString(str);
        str = NULL; hr = IAccessible_get_accName(acc, child_id(1), &str);
        str_is(what, 1, hr, str, e.name);
        str = (BSTR)1; hr = IAccessible_get_accValue(acc, child_id(1), &str);
        ok(hr == S_FALSE && !str, "%s: system menu: value hr %#lx\n", what, hr);
        str = NULL; hr = IAccessible_get_accKeyboardShortcut(acc, child_id(1), &str);
        str_is(what, 1, hr, str, e.shortcut);
        VariantInit(&v);
        hr = IAccessible_get_accRole(acc, child_id(1), &v);
        ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == ROLE_SYSTEM_MENUITEM, "%s: system menu: role hr %#lx\n", what, hr);
        VariantInit(&v);
        hr = IAccessible_get_accState(acc, child_id(1), &v);
        ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == e.state, "%s: system menu: state hr %#lx %#lx\n", what, hr,
           V_VT(&v) == VT_I4 ? V_I4(&v) : -1);
        ok(loc(acc, 1, &rc), "%s: system menu: no location\n", what);
        str = NULL; hr = IAccessible_get_accDefaultAction(acc, child_id(1), &str);
        ok(hr == DISP_E_MEMBERNOTFOUND && !str, "%s: system menu: default action hr %#lx\n", what, hr);
        SysFreeString(str);
        ok(!nav(acc, NAVDIR_NEXT, 1) && !nav(acc, NAVDIR_PREVIOUS, 1), "%s: system menu: neighbours of its only item\n", what);
        /* the item has a popup menu as its child; that is not served, so accChild is not compared */
        hr = IAccessible_get_accChild(acc, child_id(1), &disp);
        if (disp && disp != (IDispatch *)1) IDispatch_Release(disp);
        IAccessible_Release(acc);
    }
}

static void test_menus(void)
{
    static const WCHAR *const names[] = { L"File", L"Edit", L"Help" };
    static const WCHAR *const keys[] = { L"Alt+f", L"Alt+e", L"Alt+h" };
    HMENU menu = CreateMenu();
    IAccessible *acc;
    HWND hwnd;
    LONG i;
    VARIANT v;
    HRESULT hr;

    AppendMenuW(menu, MF_STRING, 1, L"&File");
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 2, L"&Edit");
    AppendMenuW(menu, MF_STRING, 3, L"&Help");
    hwnd = make_top(L"menus", WS_OVERLAPPEDWINDOW, 0, menu);

    acc = get_part(hwnd, OBJID_MENU);
    if (acc)
    {
        RECT bar, rc, prev_rc = { 0 };

        check_count("menu bar", acc, 3);
        loc(acc, CHILDID_SELF, &bar);
        for (i = 1; i <= 3; i++)
        {
            struct el e = { names[i - 1], NULL, ROLE_SYSTEM_MENUITEM, STATE_SYSTEM_FOCUSABLE | (i == 2 ? UNA : 0), NULL, keys[i - 1], S_FALSE };

            check_el("menu bar", acc, i, &e);
            ok(loc(acc, i, &rc), "menu item %ld has no location\n", i);
            ok(rc.left >= bar.left && rc.right <= bar.right && rc.top >= bar.top && rc.bottom <= bar.bottom,
               "menu item %ld %s is not inside the menu bar %s\n", i, wine_dbgstr_rect(&rc), wine_dbgstr_rect(&bar));
            if (i > 1)
                ok(rc.left >= prev_rc.right, "menu item %ld %s overlaps the one before %s\n", i, wine_dbgstr_rect(&rc), wine_dbgstr_rect(&prev_rc));
            prev_rc = rc;
            check_hit("menu bar", acc, i);
            ok(nav(acc, NAVDIR_NEXT, i) == (i < 3 ? i + 1 : 0), "menu bar: next of %ld\n", i);
            ok(nav(acc, NAVDIR_PREVIOUS, i) == i - 1, "menu bar: previous of %ld\n", i);
            ok(nav(acc, NAVDIR_RIGHT, i) == (i < 3 ? i + 1 : 0), "menu bar: right of %ld\n", i);
            ok(nav(acc, NAVDIR_LEFT, i) == i - 1, "menu bar: left of %ld\n", i);
            ok(!nav(acc, NAVDIR_UP, i) && !nav(acc, NAVDIR_DOWN, i), "menu bar: up or down of %ld\n", i);
            hr = IAccessible_accDoDefaultAction(acc, child_id(i));
            ok(hr == DISP_E_MEMBERNOTFOUND, "menu item %ld: default action hr %#lx\n", i, hr);
        }
        VariantInit(&v);
        hr = IAccessible_accNavigate(acc, NAVDIR_FIRSTCHILD, child_id(CHILDID_SELF), &v);
        ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == 1, "menu bar: first child hr %#lx\n", hr);
        VariantInit(&v);
        hr = IAccessible_accNavigate(acc, NAVDIR_LASTCHILD, child_id(CHILDID_SELF), &v);
        ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == 3, "menu bar: last child hr %#lx\n", hr);

        /* a window can change between two calls: the count of the moment decides */
        AppendMenuW(menu, MF_STRING, 4, L"&More");
        DrawMenuBar(hwnd);
        check_count("menu bar after adding an item", acc, 4);
        DeleteMenu(menu, 2, MF_BYPOSITION);
        DeleteMenu(menu, 2, MF_BYPOSITION);
        DrawMenuBar(hwnd);
        check_count("menu bar after removing items", acc, 2);
        IAccessible_Release(acc);
    }

    check_sysmenu_part("window with a menu", hwnd);

    /* the size grip has no children */
    acc = get_part(hwnd, OBJID_SIZEGRIP);
    if (acc)
    {
        LONG count = -1;
        hr = IAccessible_get_accChildCount(acc, &count);
        ok(hr == S_OK && !count, "size grip: child count hr %#lx %ld\n", hr, count);
        VariantInit(&v);
        hr = IAccessible_accNavigate(acc, NAVDIR_FIRSTCHILD, child_id(CHILDID_SELF), &v);
        ok(hr == S_FALSE && V_VT(&v) == VT_EMPTY, "size grip: first child hr %#lx\n", hr);
        IAccessible_Release(acc);
    }
    DestroyWindow(hwnd);
}

START_TEST(OleaccWindowParts)
{
    WNDCLASSW wc = { 0 };

    CoInitialize(NULL);
    wc.lpfnWndProc = host_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"OleaccWindowPartsHost";
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassW(&wc);
    test_title_bar();
    test_scroll_bars();
    test_menus();
    CoUninitialize();
}
