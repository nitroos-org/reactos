/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1+ (https://spdx.org/licenses/LGPL-2.1+)
 * PURPOSE:     The window object (OBJID_WINDOW) of oleacc and the parts that it serves
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected values were measured on Windows 10. The geometry of the title bar and of the system menu depends
 * on the theme, so those rows check relations (inside the window, above the client area), not numbers.
 */

#define COBJMACROS
#include <apitest.h>
#include <windows.h>
#include <stdio.h>
#include <oleacc.h>
#include <oleauto.h>

#define NOCHK ((const WCHAR *)(INT_PTR)-1)

enum { P_SYSMENU, P_TITLEBAR, P_MENUBAR, P_CLIENT, P_VSCROLL, P_HSCROLL, P_GRIP, P_COUNT };

static const DWORD part_objid[P_COUNT] =
    { OBJID_SYSMENU, OBJID_TITLEBAR, OBJID_MENU, OBJID_CLIENT, OBJID_VSCROLL, OBJID_HSCROLL, OBJID_SIZEGRIP };

static const WCHAR *const part_name[P_COUNT] = { L"System", NULL, L"Application", NOCHK, L"Vertical", L"Horizontal", L"Size box" };
static const WCHAR *const part_desc[P_COUNT] =
{
    L"Contains commands to manipulate the window",
    L"Displays the name of the window and contains controls to manipulate it",
    L"Contains commands to manipulate the current view or document",
    NULL,
    L"Used to change the vertical viewing area",
    L"Used to change the horizontal viewing area",
    L"Can be used to resize a window's width and height"
};
static const WCHAR *const part_shortcut[P_COUNT] = { L"Alt+Space", NULL, L"Alt", NULL, NULL, NULL, NULL };
static const LONG part_role[P_COUNT] =
    { ROLE_SYSTEM_MENUBAR, ROLE_SYSTEM_TITLEBAR, ROLE_SYSTEM_MENUBAR, ROLE_SYSTEM_CLIENT, ROLE_SYSTEM_SCROLLBAR,
      ROLE_SYSTEM_SCROLLBAR, ROLE_SYSTEM_GRIP };

static LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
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

static HWND make_top(const WCHAR *title, DWORD style, HMENU menu, int w, int h)
{
    HWND hwnd = CreateWindowExW(0, L"OleaccWindowObjectHost", title, style | WS_VISIBLE, 40, 40, w, h,
                                NULL, menu, GetModuleHandleW(NULL), NULL);
    pump();
    return hwnd;
}

static HWND make_child(HWND parent, const WCHAR *cls, const WCHAR *text, DWORD style, int x, int y, int w, int h)
{
    return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, w, h, parent, NULL,
                           GetModuleHandleW(NULL), NULL);
}

static VARIANT self_id(void)
{
    VARIANT v;
    VariantInit(&v);
    V_VT(&v) = VT_I4;
    V_I4(&v) = CHILDID_SELF;
    return v;
}

static IAccessible *get_obj(HWND hwnd, DWORD objid)
{
    IAccessible *acc = NULL;
    HRESULT hr = AccessibleObjectFromWindow(hwnd, objid, &IID_IAccessible, (void **)&acc);

    ok(hr == S_OK && acc, "object %#lx of %p: hr %#lx\n", objid, hwnd, hr);
    return hr == S_OK ? acc : NULL;
}

static IAccessible *to_acc(IDispatch *disp)
{
    IAccessible *acc = NULL;

    if (disp)
        IDispatch_QueryInterface(disp, &IID_IAccessible, (void **)&acc);
    return acc;
}

static HWND window_of(IAccessible *acc)
{
    HWND hwnd = NULL;

    WindowFromAccessibleObject(acc, &hwnd);
    return hwnd;
}

static LONG role_of(IAccessible *acc)
{
    VARIANT v, id = self_id();

    VariantInit(&v);
    if (IAccessible_get_accRole(acc, id, &v) != S_OK || V_VT(&v) != VT_I4)
        return -1;
    return V_I4(&v);
}

static void check_str(const char *what, HRESULT hr, BSTR str, const WCHAR *expect)
{
    if (expect == NOCHK)
    {
        SysFreeString(str);
        return;
    }
    if (!expect)
    {
        ok(hr == S_FALSE && !str, "%s: expected no string, hr %#lx string %s\n", what, hr, wine_dbgstr_w(str));
    }
    else
    {
        ok(hr == S_OK && str && !wcscmp(str, expect), "%s: hr %#lx string %s, expected %s\n", what, hr,
           wine_dbgstr_w(str), wine_dbgstr_w(expect));
    }
    SysFreeString(str);
}

static BOOL rect_of(IAccessible *acc, RECT *rc, HRESULT *phr)
{
    VARIANT id = self_id();
    LONG x = -1, y = -1, w = -1, h = -1;
    HRESULT hr = IAccessible_accLocation(acc, &x, &y, &w, &h, id);

    SetRect(rc, x, y, x + w, y + h);
    *phr = hr;
    return hr == S_OK;
}

static void check_basics(const char *what, IAccessible *acc, int part, HWND hwnd)
{
    VARIANT id = self_id(), v;
    BSTR str;
    HRESULT hr;
    ok(window_of(acc) == hwnd, "%s: WindowFromAccessibleObject gives %p, expected %p\n", what, window_of(acc), hwnd);
    ok(role_of(acc) == (part < 0 ? ROLE_SYSTEM_WINDOW : part_role[part]), "%s: role %ld\n", what, role_of(acc));

    str = (BSTR)1; hr = IAccessible_get_accValue(acc, id, &str);
    if (part != P_TITLEBAR && part != P_VSCROLL && part != P_HSCROLL)
        check_str(what, hr, str == (BSTR)1 ? NULL : str, NULL);
    else
        SysFreeString(str == (BSTR)1 ? NULL : str);

    str = (BSTR)1; hr = IAccessible_get_accHelp(acc, id, &str);
    ok(hr == (part < 0 ? DISP_E_MEMBERNOTFOUND : S_FALSE), "%s: accHelp hr %#lx\n", what, hr);
    SysFreeString(str == (BSTR)1 ? NULL : str);

    VariantInit(&v);
    hr = IAccessible_get_accSelection(acc, &v);
    ok(hr == S_FALSE && V_VT(&v) == VT_EMPTY, "%s: accSelection hr %#lx vt %d\n", what, hr, V_VT(&v));

    hr = IAccessible_put_accName(acc, id, (BSTR)L"x");
    ok(hr == S_FALSE, "%s: put_accName hr %#lx\n", what, hr);
    hr = IAccessible_put_accValue(acc, id, (BSTR)L"x");
    ok(hr == ((part == P_VSCROLL || part == P_HSCROLL) ? DISP_E_TYPEMISMATCH : S_FALSE), "%s: put_accValue hr %#lx\n", what, hr);

    /* the window object and the parts without elements of their own have no child 1 (the others have elements) */
    if (part < 0 || part == P_CLIENT || part == P_GRIP)
    {
        LONG x, y, w, h;

        id = self_id(); V_I4(&id) = 1;
        VariantInit(&v);
        hr = IAccessible_get_accState(acc, id, &v);
        ok(hr == E_INVALIDARG, "%s: accState of child 1 hr %#lx\n", what, hr);
        hr = IAccessible_accLocation(acc, &x, &y, &w, &h, id);
        ok(hr == E_INVALIDARG, "%s: accLocation of child 1 hr %#lx\n", what, hr);
    }
}

/* what Windows gives for the part: there or not, with the geometry checked against the window */
static void check_part(const char *what, IAccessible *acc, int part, HWND hwnd, BOOL there, BOOL has_scroll_bars)
{
    VARIANT id = self_id(), v;
    BSTR str;
    HRESULT hr;
    RECT rc, wr, client, other;
    char tag[200];
    LONG state, expect_state;

    sprintf(tag, "%s", what);
    if (part != P_CLIENT)
        check_basics(tag, acc, part, hwnd);
    else
        ok(window_of(acc) == hwnd, "%s: WindowFromAccessibleObject gives %p, expected %p\n", tag, window_of(acc), hwnd);

    str = NULL; hr = IAccessible_get_accName(acc, id, &str);
    if (part == P_SYSMENU || part == P_MENUBAR || part == P_VSCROLL || part == P_HSCROLL)
        check_str(tag, hr, str, part_name[part]);
    else if (part == P_GRIP)
        check_str(tag, hr, str, there ? part_name[part] : NULL);
    else
        SysFreeString(str);

    str = NULL; hr = IAccessible_get_accDescription(acc, id, &str);
    if (part == P_CLIENT)
        check_str(tag, hr, str, NOCHK);
    else
        check_str(tag, hr, str, (part == P_GRIP && !there) ? NULL : part_desc[part]);

    str = NULL; hr = IAccessible_get_accKeyboardShortcut(acc, id, &str);
    if (part != P_CLIENT)
        check_str(tag, hr, str, there ? part_shortcut[part] : NULL);
    else
        SysFreeString(str);

    if (part != P_CLIENT)
    {
        str = NULL; hr = IAccessible_get_accDefaultAction(acc, id, &str);
        ok(hr == (part == P_GRIP ? S_FALSE : DISP_E_MEMBERNOTFOUND), "%s: default action hr %#lx\n", tag, hr);
        SysFreeString(str);
    }

    if (part != P_CLIENT)
    {
        VariantInit(&v);
        hr = IAccessible_get_accState(acc, id, &v);
        if (!there)
            expect_state = STATE_SYSTEM_INVISIBLE | (part == P_GRIP ? STATE_SYSTEM_UNAVAILABLE : 0);
        else if (part == P_SYSMENU || part == P_TITLEBAR || part == P_MENUBAR)
            expect_state = STATE_SYSTEM_FOCUSABLE;
        else
        {
            SCROLLBARINFO sbi = { sizeof(sbi) };

            expect_state = 0;
            if (part != P_GRIP && GetScrollBarInfo(hwnd, part == P_VSCROLL ? OBJID_VSCROLL : OBJID_HSCROLL, &sbi))
                expect_state = sbi.rgstate[0] & STATE_SYSTEM_UNAVAILABLE;
        }
        state = V_VT(&v) == VT_I4 ? V_I4(&v) : -1;
        ok(hr == S_OK && state == expect_state, "%s: state %#lx, expected %#lx\n", tag, state, expect_state);
    }

    GetWindowRect(hwnd, &wr);
    hr = S_OK;
    if (!there)
    {
        ok(!rect_of(acc, &rc, &hr) && hr == S_FALSE && IsRectEmpty(&rc), "%s: absent part: hr %#lx rect %ld,%ld %ldx%ld\n",
           tag, hr, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top);
        return;
    }
    ok(rect_of(acc, &rc, &hr), "%s: location hr %#lx\n", tag, hr);
    ok(rc.left >= wr.left && rc.top >= wr.top && rc.right <= wr.right && rc.bottom <= wr.bottom && !IsRectEmpty(&rc),
       "%s: part %ld,%ld-%ld,%ld outside of the window %ld,%ld-%ld,%ld\n", tag, rc.left, rc.top, rc.right, rc.bottom,
       wr.left, wr.top, wr.right, wr.bottom);
    if (part == P_CLIENT)
    {
        POINT pt = { 0, 0 };

        GetClientRect(hwnd, &client);
        ClientToScreen(hwnd, &pt);
        ok(rc.left == pt.x && rc.top == pt.y && rc.right - rc.left == client.right && rc.bottom - rc.top == client.bottom,
           "%s: client part is not the client rectangle\n", tag);
    }
    else if (part == P_TITLEBAR)
    {
        GetClientRect(hwnd, &client);
        other.left = 0; other.top = 0;
        ClientToScreen(hwnd, (POINT *)&other);
        ok(rc.bottom <= other.top, "%s: title bar (bottom %ld) is not above the client area (top %ld)\n", tag, rc.bottom, other.top);
    }
    else if (part == P_MENUBAR)
    {
        MENUBARINFO mbi = { sizeof(mbi) };

        if (GetMenuBarInfo(hwnd, OBJID_MENU, 0, &mbi))
            ok(EqualRect(&rc, &mbi.rcBar), "%s: menu bar is not the rectangle of GetMenuBarInfo\n", tag);
    }
    else if (part == P_VSCROLL || part == P_HSCROLL)
    {
        SCROLLBARINFO sbi = { sizeof(sbi) };

        if (GetScrollBarInfo(hwnd, part == P_VSCROLL ? OBJID_VSCROLL : OBJID_HSCROLL, &sbi))
            ok(EqualRect(&rc, &sbi.rcScrollBar), "%s: scroll bar is not the rectangle of GetScrollBarInfo\n", tag);
    }
    (void)has_scroll_bars;
}

static void check_parts(const char *what, HWND hwnd, const BOOL there[P_COUNT])
{
    IAccessible *win = get_obj(hwnd, OBJID_WINDOW), *part;
    VARIANT kids[P_COUNT + 1], id = self_id();
    LONG got = -1, count = -1, i;
    IEnumVARIANT *en = NULL;
    ULONG fetched;
    HRESULT hr;
    char tag[200];

    if (!win)
        return;
    hr = IAccessible_get_accChildCount(win, &count);
    ok(hr == S_OK && count == P_COUNT, "%s: child count hr %#lx %ld\n", what, hr, count);
    hr = AccessibleChildren(win, 0, P_COUNT + 1, kids, &got);
    ok(got == P_COUNT, "%s: AccessibleChildren hr %#lx got %ld\n", what, hr, got);
    for (i = 0; i < got && i < P_COUNT; i++)
    {
        ok(V_VT(&kids[i]) == VT_DISPATCH, "%s: child %ld vt %d\n", what, i, V_VT(&kids[i]));
        part = V_VT(&kids[i]) == VT_DISPATCH ? to_acc(V_DISPATCH(&kids[i])) : NULL;
        if (part)
        {
            sprintf(tag, "%s, part %ld", what, i);
            check_part(tag, part, i, hwnd, there[i], FALSE);
            IAccessible_Release(part);
        }
        VariantClear(&kids[i]);
        /* the object that AccessibleObjectFromWindow gives for that id is the same part */
        if (i != P_CLIENT)
        {
            part = get_obj(hwnd, part_objid[i]);
            if (part)
            {
                sprintf(tag, "%s, object id of part %ld", what, i);
                check_part(tag, part, i, hwnd, there[i], FALSE);
                IAccessible_Release(part);
            }
        }
    }

    hr = IAccessible_QueryInterface(win, &IID_IEnumVARIANT, (void **)&en);
    ok(hr == S_OK && en, "%s: no IEnumVARIANT\n", what);
    if (en)
    {
        IEnumVARIANT_Reset(en);
        fetched = 0; hr = IEnumVARIANT_Next(en, 3, kids, &fetched);
        ok(hr == S_OK && fetched == 3, "%s: Next(3) hr %#lx fetched %lu\n", what, hr, fetched);
        for (i = 0; i < (LONG)fetched; i++) VariantClear(&kids[i]);
        hr = IEnumVARIANT_Skip(en, 2);
        ok(hr == S_OK, "%s: Skip(2) hr %#lx\n", what, hr);
        fetched = 0; hr = IEnumVARIANT_Next(en, 10, kids, &fetched);
        ok(hr == S_FALSE && fetched == 2, "%s: Next(10) hr %#lx fetched %lu\n", what, hr, fetched);
        for (i = 0; i < (LONG)fetched; i++) VariantClear(&kids[i]);
        hr = IEnumVARIANT_Skip(en, 20);
        ok(hr == S_FALSE, "%s: Skip(20) hr %#lx\n", what, hr);
        hr = IEnumVARIANT_Reset(en);
        ok(hr == S_OK, "%s: Reset hr %#lx\n", what, hr);
        {
            IEnumVARIANT *clone = NULL;
            hr = IEnumVARIANT_Clone(en, &clone);
            ok(hr == S_OK && clone, "%s: Clone hr %#lx\n", what, hr);
            if (clone) IEnumVARIANT_Release(clone);
        }
        IEnumVARIANT_Release(en);
    }
    (void)id;
    IAccessible_Release(win);
}

static void check_window_object(const char *what, HWND hwnd, LONG expect_state, BOOL named, const WCHAR *name)
{
    IAccessible *acc = get_obj(hwnd, OBJID_WINDOW), *client, *parent_acc;
    VARIANT id = self_id(), v;
    IDispatch *disp = NULL;
    BSTR str;
    HRESULT hr;
    RECT rc, wr;
    LONG state;

    if (!acc)
        return;
    check_basics(what, acc, -1, hwnd);

    str = NULL; hr = IAccessible_get_accName(acc, id, &str);
    if (named)
        check_str(what, hr, str, name);
    else
        SysFreeString(str);

    client = get_obj(hwnd, OBJID_CLIENT);
    if (client)
    {
        BSTR cname = NULL, wname = NULL;
        HRESULT hc = IAccessible_get_accName(client, id, &cname), hw = IAccessible_get_accName(acc, id, &wname);
        ok(hc == hw && ((!cname && !wname) || (cname && wname && !wcscmp(cname, wname))),
           "%s: the name of the window object %s differs from the one of the client object %s\n", what,
           wine_dbgstr_w(wname), wine_dbgstr_w(cname));
        SysFreeString(cname); SysFreeString(wname);
        IAccessible_Release(client);
    }

    VariantInit(&v);
    hr = IAccessible_get_accState(acc, id, &v);
    state = V_VT(&v) == VT_I4 ? V_I4(&v) : -1;
    ok(hr == S_OK && (state & ~STATE_SYSTEM_FOCUSED) == expect_state, "%s: state %#lx, expected %#lx\n", what, state, expect_state);

    GetWindowRect(hwnd, &wr);
    ok(rect_of(acc, &rc, &hr) && EqualRect(&rc, &wr), "%s: location hr %#lx %ld,%ld %ldx%ld\n", what, hr, rc.left, rc.top,
       rc.right - rc.left, rc.bottom - rc.top);

    hr = IAccessible_get_accParent(acc, &disp);
    ok(hr == S_OK && disp, "%s: parent hr %#lx\n", what, hr);
    parent_acc = to_acc(disp);
    if (parent_acc)
    {
        HWND expect = GetAncestor(hwnd, GA_PARENT);
        HWND got = window_of(parent_acc);
        ok(role_of(parent_acc) == ROLE_SYSTEM_CLIENT, "%s: the parent is not a client object (role %ld)\n", what, role_of(parent_acc));
        ok(got == expect, "%s: the parent is the window %p, expected %p\n", what, got, expect);
        IAccessible_Release(parent_acc);
    }
    if (disp)
        IDispatch_Release(disp);

    disp = (IDispatch *)1;
    hr = IAccessible_get_accChild(acc, id, &disp);
    ok(hr == S_OK && disp != (IDispatch *)1 && disp, "%s: accChild(self) hr %#lx\n", what, hr);
    if (hr == S_OK && disp != (IDispatch *)1 && disp)
        IDispatch_Release(disp);
    V_I4(&id) = 1;
    disp = (IDispatch *)1;
    hr = IAccessible_get_accChild(acc, id, &disp);
    ok(hr == E_INVALIDARG, "%s: accChild(1) hr %#lx\n", what, hr);

    IAccessible_Release(acc);
}

static void check_hit_test(const char *what, HWND hwnd, BOOL border)
{
    IAccessible *win = get_obj(hwnd, OBJID_WINDOW), *part, *p2;
    RECT wr, rc;
    HRESULT hr;
    VARIANT v;
    POINT pt;
    LONG role;

    if (!win)
        return;
    GetWindowRect(hwnd, &wr);

    VariantInit(&v);
    hr = IAccessible_accHitTest(win, wr.left - 5, wr.top - 5, &v);
    ok(hr == S_FALSE && V_VT(&v) == VT_EMPTY, "%s: hit test outside: hr %#lx vt %d\n", what, hr, V_VT(&v));

    pt.x = 0; pt.y = 0;
    ClientToScreen(hwnd, &pt);
    GetClientRect(hwnd, &rc);
    VariantInit(&v);
    hr = IAccessible_accHitTest(win, pt.x + rc.right / 2, pt.y + rc.bottom / 2, &v);
    part = hr == S_OK && V_VT(&v) == VT_DISPATCH ? to_acc(V_DISPATCH(&v)) : NULL;
    ok(part != NULL, "%s: hit test in the client area: hr %#lx vt %d\n", what, hr, V_VT(&v));
    if (part)
    {
        ok(role_of(part) == ROLE_SYSTEM_CLIENT && window_of(part) == hwnd, "%s: the client area gives role %ld\n", what, role_of(part));
        IAccessible_Release(part);
    }
    VariantClear(&v);

    /* the middle of the title bar */
    part = get_obj(hwnd, OBJID_TITLEBAR);
    if (part)
    {
        HRESULT hr2;
        if (rect_of(part, &rc, &hr2))
        {
            VariantInit(&v);
            hr = IAccessible_accHitTest(win, (rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2, &v);
            p2 = hr == S_OK && V_VT(&v) == VT_DISPATCH ? to_acc(V_DISPATCH(&v)) : NULL;
            role = p2 ? role_of(p2) : -1;
            ok(role == ROLE_SYSTEM_TITLEBAR, "%s: hit test on the title bar: hr %#lx role %ld\n", what, hr, role);
            if (p2) IAccessible_Release(p2);
            VariantClear(&v);
        }
        IAccessible_Release(part);
    }
    if (border)
    {
        /* inside the window, in the frame: the window itself */
        VariantInit(&v);
        hr = IAccessible_accHitTest(win, wr.left + 1, wr.top + (wr.bottom - wr.top) / 2, &v);
        ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == CHILDID_SELF, "%s: hit test on the frame: hr %#lx vt %d\n", what, hr, V_VT(&v));
    }
    IAccessible_Release(win);
}

static void check_nav(const char *what, IAccessible *acc, LONG dir, HWND expect_hwnd, LONG expect_role)
{
    VARIANT id = self_id(), end;
    HRESULT hr;
    IAccessible *res;

    VariantInit(&end);
    hr = IAccessible_accNavigate(acc, dir, id, &end);
    if (expect_role < 0)
    {
        ok(hr == S_FALSE && V_VT(&end) == VT_EMPTY, "%s: navigation %ld: hr %#lx vt %d, expected nothing\n", what, dir, hr, V_VT(&end));
        VariantClear(&end);
        return;
    }
    res = hr == S_OK && V_VT(&end) == VT_DISPATCH ? to_acc(V_DISPATCH(&end)) : NULL;
    ok(res != NULL, "%s: navigation %ld: hr %#lx vt %d\n", what, dir, hr, V_VT(&end));
    if (res)
    {
        ok(window_of(res) == expect_hwnd, "%s: navigation %ld gives the window %p, expected %p\n", what, dir, window_of(res), expect_hwnd);
        ok(role_of(res) == expect_role, "%s: navigation %ld gives role %ld, expected %ld\n", what, dir, role_of(res), expect_role);
        IAccessible_Release(res);
    }
    VariantClear(&end);
}

static void check_part_nav(const char *what, HWND hwnd, int part, int expect_next, int expect_prev)
{
    IAccessible *acc = part == P_CLIENT ? get_obj(hwnd, OBJID_CLIENT) : get_obj(hwnd, part_objid[part]);
    char tag[200];

    if (!acc)
        return;
    sprintf(tag, "%s, part %d", what, part);
    /* the client object is the one of the client, its navigation is not the one of the part */
    if (part != P_CLIENT)
    {
        check_nav(tag, acc, NAVDIR_NEXT, hwnd, expect_next < 0 ? -1 : part_role[expect_next]);
        check_nav(tag, acc, NAVDIR_PREVIOUS, hwnd, expect_prev < 0 ? -1 : part_role[expect_prev]);
    }
    IAccessible_Release(acc);
}

static void test_top_windows(void)
{
    HMENU menu = CreateMenu();
    HWND hwnd;
    BOOL all[P_COUNT] = { TRUE, TRUE, TRUE, TRUE, TRUE, TRUE, TRUE };
    BOOL plain[P_COUNT] = { TRUE, TRUE, FALSE, TRUE, FALSE, FALSE, FALSE };
    BOOL vonly[P_COUNT] = { TRUE, TRUE, FALSE, TRUE, TRUE, FALSE, FALSE };
    BOOL caption[P_COUNT] = { FALSE, TRUE, FALSE, TRUE, FALSE, FALSE, FALSE };
    BOOL popup[P_COUNT] = { FALSE, FALSE, FALSE, TRUE, FALSE, FALSE, FALSE };
    BOOL nobox[P_COUNT] = { TRUE, TRUE, FALSE, TRUE, FALSE, FALSE, FALSE };
    const LONG sized = STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_MOVEABLE | STATE_SYSTEM_SIZEABLE;

    AppendMenuW(menu, MF_STRING, 1, L"&File");
    AppendMenuW(menu, MF_STRING, 2, L"&Edit");

    hwnd = make_top(L"Top full", WS_OVERLAPPEDWINDOW | WS_VSCROLL | WS_HSCROLL, menu, 400, 300);
    check_window_object("top window, menu bar and both scroll bars", hwnd, sized, TRUE, L"Top full");
    check_parts("top window, menu bar and both scroll bars", hwnd, all);
    check_hit_test("top window, menu bar and both scroll bars", hwnd, TRUE);
    check_part_nav("top window, menu bar and both scroll bars", hwnd, P_SYSMENU, P_TITLEBAR, -1);
    check_part_nav("top window, menu bar and both scroll bars", hwnd, P_TITLEBAR, P_MENUBAR, P_SYSMENU);
    check_part_nav("top window, menu bar and both scroll bars", hwnd, P_MENUBAR, P_CLIENT, P_TITLEBAR);
    check_part_nav("top window, menu bar and both scroll bars", hwnd, P_VSCROLL, P_HSCROLL, P_CLIENT);
    check_part_nav("top window, menu bar and both scroll bars", hwnd, P_GRIP, -1, P_HSCROLL);
    DestroyWindow(hwnd);

    hwnd = make_top(L"Top plain", WS_OVERLAPPEDWINDOW, NULL, 400, 300);
    check_window_object("top window, plain", hwnd, sized, TRUE, L"Top plain");
    check_parts("top window, plain", hwnd, plain);
    check_part_nav("top window, plain", hwnd, P_TITLEBAR, P_CLIENT, P_SYSMENU);
    check_part_nav("top window, plain", hwnd, P_MENUBAR, P_CLIENT, P_TITLEBAR);
    check_part_nav("top window, plain", hwnd, P_VSCROLL, -1, P_CLIENT);
    DestroyWindow(hwnd);

    hwnd = make_top(L"Top vscroll", WS_OVERLAPPEDWINDOW | WS_VSCROLL, NULL, 400, 300);
    check_window_object("top window, vertical scroll bar", hwnd, sized, TRUE, L"Top vscroll");
    check_parts("top window, vertical scroll bar", hwnd, vonly);
    DestroyWindow(hwnd);

    hwnd = make_top(L"Top caption", WS_CAPTION, NULL, 400, 300);
    check_window_object("top window, caption only", hwnd, STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_MOVEABLE, TRUE, L"Top caption");
    check_parts("top window, caption only", hwnd, caption);
    DestroyWindow(hwnd);

    hwnd = make_top(L"Top popup", WS_POPUP | WS_BORDER, NULL, 400, 300);
    check_window_object("top window, popup", hwnd, STATE_SYSTEM_FOCUSABLE, TRUE, L"Top popup");
    check_parts("top window, popup", hwnd, popup);
    DestroyWindow(hwnd);

    hwnd = make_top(L"Top nobox", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, NULL, 400, 300);
    check_window_object("top window, system menu without buttons", hwnd, STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_MOVEABLE, TRUE, L"Top nobox");
    check_parts("top window, system menu without buttons", hwnd, nobox);
    DestroyWindow(hwnd);

    hwnd = make_top(L"Top disabled", WS_OVERLAPPEDWINDOW | WS_DISABLED, NULL, 400, 300);
    check_window_object("top window, disabled", hwnd, sized | STATE_SYSTEM_UNAVAILABLE, TRUE, L"Top disabled");
    DestroyWindow(hwnd);

    hwnd = make_top(L"Top minimized", WS_OVERLAPPEDWINDOW | WS_MINIMIZE, NULL, 400, 300);
    check_window_object("top window, minimized", hwnd, sized | STATE_SYSTEM_INVISIBLE, TRUE, L"Top minimized");
    DestroyWindow(hwnd);

    hwnd = make_top(L"Top hidden", WS_OVERLAPPEDWINDOW, NULL, 400, 300);
    ShowWindow(hwnd, SW_HIDE);
    check_window_object("top window, hidden", hwnd, sized | STATE_SYSTEM_INVISIBLE, TRUE, L"Top hidden");
    DestroyWindow(hwnd);
    DestroyMenu(menu);
}

static void test_child_windows(void)
{
    BOOL child[P_COUNT] = { FALSE, FALSE, FALSE, TRUE, FALSE, FALSE, FALSE };
    BOOL with_v[P_COUNT] = { FALSE, FALSE, FALSE, TRUE, TRUE, FALSE, FALSE };
    HWND top, b1, b2, b3, edit, hidden, off, multi;
    IAccessible *acc;

    top = make_top(L"Controls", WS_OVERLAPPEDWINDOW, NULL, 500, 400);
    b1 = make_child(top, L"Button", L"&Push", BS_PUSHBUTTON, 5, 5, 100, 25);
    b2 = make_child(top, L"Button", L"Two", BS_PUSHBUTTON, 5, 40, 100, 25);
    b3 = make_child(top, L"Button", L"Three", BS_PUSHBUTTON, 5, 75, 100, 25);
    edit = make_child(top, L"Edit", L"text", 0, 5, 110, 100, 25);
    multi = make_child(top, L"Edit", L"a\r\nb\r\nc\r\nd\r\ne\r\nf\r\ng", WS_VSCROLL | ES_MULTILINE, 5, 145, 100, 50);
    hidden = make_child(top, L"Button", L"hidden", BS_PUSHBUTTON, 220, 5, 60, 20);
    ShowWindow(hidden, SW_HIDE);
    off = make_child(top, L"Button", L"off", BS_PUSHBUTTON | WS_DISABLED, 220, 30, 60, 20);
    pump();

    check_window_object("button", b1, STATE_SYSTEM_FOCUSABLE, TRUE, L"Push");
    check_parts("button", b1, child);
    check_window_object("edit", edit, STATE_SYSTEM_FOCUSABLE, FALSE, NULL);
    check_parts("edit", edit, child);
    check_window_object("multiline edit with a vertical scroll bar", multi, STATE_SYSTEM_FOCUSABLE, FALSE, NULL);
    check_parts("multiline edit with a vertical scroll bar", multi, with_v);
    check_window_object("hidden button", hidden, STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_INVISIBLE, TRUE, L"hidden");
    check_window_object("disabled button", off, STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_UNAVAILABLE, TRUE, L"off");

    acc = get_obj(b1, OBJID_WINDOW);
    if (acc)
    {
        VARIANT v;
        HRESULT hr;

        /* a window without parts that are there: the client is the first and the last */
        check_nav("button", acc, NAVDIR_FIRSTCHILD, b1, ROLE_SYSTEM_PUSHBUTTON);
        check_nav("button", acc, NAVDIR_LASTCHILD, b1, ROLE_SYSTEM_PUSHBUTTON);
        /* the sibling windows: next is the one that was created after, there is none before the first */
        check_nav("first button", acc, NAVDIR_NEXT, b2, ROLE_SYSTEM_WINDOW);
        check_nav("first button", acc, NAVDIR_PREVIOUS, NULL, -1);
        VariantInit(&v);
        hr = IAccessible_get_accFocus(acc, &v);
        ok(hr == S_FALSE && V_VT(&v) == VT_EMPTY, "button without the focus: accFocus hr %#lx vt %d\n", hr, V_VT(&v));
        IAccessible_Release(acc);
    }
    acc = get_obj(off, OBJID_WINDOW);
    if (acc)
    {
        check_nav("last child", acc, NAVDIR_NEXT, off, -1);
        check_nav("last child", acc, NAVDIR_PREVIOUS, multi, ROLE_SYSTEM_WINDOW); /* the hidden window between is passed over */
        IAccessible_Release(acc);
    }
    (void)b3;

    /* the focus */
    SetForegroundWindow(top);
    SetFocus(b2);
    pump();
    if (GetForegroundWindow() == top && GetFocus() == b2)
    {
        VARIANT v;
        HRESULT hr;
        LONG state;
        IAccessible *w2 = get_obj(b2, OBJID_WINDOW), *wt = get_obj(top, OBJID_WINDOW), *f;

        if (w2)
        {
            VariantInit(&v);
            hr = IAccessible_get_accState(w2, self_id(), &v);
            state = V_VT(&v) == VT_I4 ? V_I4(&v) : -1;
            ok(hr == S_OK && (state & STATE_SYSTEM_FOCUSED), "focused button: state %#lx\n", state);
            VariantInit(&v);
            hr = IAccessible_get_accFocus(w2, &v);
            f = hr == S_OK && V_VT(&v) == VT_DISPATCH ? to_acc(V_DISPATCH(&v)) : NULL;
            ok(f && window_of(f) == b2 && role_of(f) == ROLE_SYSTEM_PUSHBUTTON, "focused button: accFocus hr %#lx\n", hr);
            if (f) IAccessible_Release(f);
            VariantClear(&v);
            IAccessible_Release(w2);
        }
        if (wt)
        {
            VariantInit(&v);
            hr = IAccessible_get_accState(wt, self_id(), &v);
            state = V_VT(&v) == VT_I4 ? V_I4(&v) : -1;
            ok(hr == S_OK && !(state & STATE_SYSTEM_FOCUSED), "window with a focused child: state %#lx\n", state);
            VariantInit(&v);
            hr = IAccessible_get_accFocus(wt, &v);
            f = hr == S_OK && V_VT(&v) == VT_DISPATCH ? to_acc(V_DISPATCH(&v)) : NULL;
            ok(f && window_of(f) == top && role_of(f) == ROLE_SYSTEM_CLIENT, "window with a focused child: accFocus hr %#lx\n", hr);
            if (f) IAccessible_Release(f);
            VariantClear(&v);
            IAccessible_Release(wt);
        }
    }
    else
        skip("the focus could not be set\n");
    DestroyWindow(top);
}

START_TEST(OleaccWindowObject)
{
    WNDCLASSW wc = { 0 };

    CoInitialize(NULL);
    wc.lpfnWndProc = host_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"OleaccWindowObjectHost";
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    RegisterClassW(&wc);
    test_top_windows();
    test_child_windows();
    CoUninitialize();
}
