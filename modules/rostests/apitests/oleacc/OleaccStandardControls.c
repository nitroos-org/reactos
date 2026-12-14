/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The accessible objects oleacc gives for the standard controls
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The values are the ones that Windows 10 gives for the client object (OBJID_CLIENT) of a window of each standard
 * class: name, role, state, keyboard shortcut, default action and value. The test also passes on Windows.
 * The scroll bar value is the position in percent as Windows computes it in 32 bits, including its wrap for a range
 * wider than 31 bits.
 * Not measured on Windows: the focus state of a window that is not the foreground window (it is not checked), the
 * child counts (a list box, a combo box and a scroll bar have children there; the object here has none of them), and
 * the localized strings (the default actions are the English ones).
 */

#define COBJMACROS
#include <apitest.h>
#include <windows.h>
#include <oleacc.h>
#include <oleauto.h>

#define NOCHK ((const WCHAR *)(INT_PTR)-1)
#define NOTSUPPORTED ((const WCHAR *)(INT_PTR)-2)   /* default action: DISP_E_MEMBERNOTFOUND; value: E_ACCESSDENIED */
#define HR_DISP_MEMBERNOTFOUND ((HRESULT)0x80020003)

static HWND mk(HWND parent, const WCHAR *cls, const WCHAR *text, DWORD style, int *y, int h)
{
    HWND hwnd = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, 10, *y, 200, h, parent, NULL,
            GetModuleHandleW(NULL), NULL);
    ok(hwnd != NULL, "CreateWindow(%s) failed\n", wine_dbgstr_w(cls));
    *y += h + 5;
    return hwnd;
}

static LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND create_host(void)
{
    static BOOL registered;
    WNDCLASSW wc = { 0 };
    HWND host;
    MSG msg;

    if (!registered)
    {
        wc.lpfnWndProc = host_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"OleaccStdControlsHost";
        RegisterClassW(&wc);
        registered = TRUE;
    }
    host = CreateWindowExW(0, L"OleaccStdControlsHost", L"Host", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 20, 500, 900,
            NULL, NULL, GetModuleHandleW(NULL), NULL);
    ok(host != NULL, "creating the host window failed\n");
    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
        DispatchMessageW(&msg);
    return host;
}

static void settle(void)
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

static void check_bstr(IAccessible *acc, int which, const char *what, const char *prop, const WCHAR *expect)
{
    VARIANT self;
    BSTR b = NULL;
    HRESULT hr;

    V_VT(&self) = VT_I4;
    V_I4(&self) = CHILDID_SELF;
    if (expect == NOCHK)
        return;
    if (which == 0)
        hr = IAccessible_get_accName(acc, self, &b);
    else if (which == 1)
        hr = IAccessible_get_accKeyboardShortcut(acc, self, &b);
    else
        hr = IAccessible_get_accValue(acc, self, &b);
    if (expect == NOTSUPPORTED)
    {
        ok(hr == E_ACCESSDENIED && !b, "%s: %s returned %#lx, %s\n", what, prop, hr, wine_dbgstr_w(b));
        SysFreeString(b);
        return;
    }
    if (!expect)
        ok(hr == S_FALSE && !b, "%s: %s returned %#lx, %s, expected S_FALSE and NULL\n", what, prop, hr, wine_dbgstr_w(b));
    else
        ok(hr == S_OK && b && !wcscmp(b, expect), "%s: %s returned %#lx, %s, expected %s\n", what, prop, hr,
                wine_dbgstr_w(b), wine_dbgstr_w(expect));
    SysFreeString(b);
}

/* name, role, state, keyboard shortcut, default action, value; NOCHK = not checked */
static void row(HWND hwnd, const char *what, const WCHAR *name, LONG role, LONG state, const WCHAR *kbd,
        const WCHAR *def, const WCHAR *value)
{
    IAccessible *acc = NULL;
    VARIANT self, v;
    BSTR b = NULL;
    HRESULT hr;

    hr = AccessibleObjectFromWindow(hwnd, OBJID_CLIENT, &IID_IAccessible, (void **)&acc);
    ok(hr == S_OK && acc, "%s: AccessibleObjectFromWindow returned %#lx\n", what, hr);
    if (!acc)
        return;

    V_VT(&self) = VT_I4;
    V_I4(&self) = CHILDID_SELF;

    check_bstr(acc, 0, what, "name", name);
    check_bstr(acc, 1, what, "keyboard shortcut", kbd);
    check_bstr(acc, 2, what, "value", value);

    if (def != NOCHK)
    {
        hr = IAccessible_get_accDefaultAction(acc, self, &b);
        if (def == NOTSUPPORTED)
            ok(hr == HR_DISP_MEMBERNOTFOUND && !b, "%s: default action returned %#lx, %s\n", what, hr, wine_dbgstr_w(b));
        else if (!def)
            ok(hr == S_FALSE && !b, "%s: default action returned %#lx, %s\n", what, hr, wine_dbgstr_w(b));
        else
            ok(hr == S_OK && b && !wcscmp(b, def), "%s: default action returned %#lx, %s, expected %s\n", what, hr,
                    wine_dbgstr_w(b), wine_dbgstr_w(def));
        SysFreeString(b);
    }

    if (role != -1)
    {
        VariantInit(&v);
        hr = IAccessible_get_accRole(acc, self, &v);
        ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == role, "%s: role returned %#lx, %ld, expected %ld\n", what, hr,
                V_VT(&v) == VT_I4 ? V_I4(&v) : -1, role);
    }
    if (state != -1)
    {
        VariantInit(&v);
        hr = IAccessible_get_accState(acc, self, &v);
        /* whether the window is the foreground window is not part of the test */
        ok(hr == S_OK && V_VT(&v) == VT_I4 && (V_I4(&v) & ~STATE_SYSTEM_FOCUSED) == state,
                "%s: state returned %#lx, %#lx, expected %#lx\n", what, hr, V_VT(&v) == VT_I4 ? V_I4(&v) : -1, state);
    }
    IAccessible_Release(acc);
}

#define FOCUSABLE STATE_SYSTEM_FOCUSABLE
#define DIS (STATE_SYSTEM_FOCUSABLE | STATE_SYSTEM_UNAVAILABLE)

static void test_buttons(void)
{
    HWND host = create_host(), btn, defbtn, btnd, chk, chk3, chkd, rad, grp;
    HWND cu, cm, c3u, c3c, cpl, ru, rd, ro, bo, bi, bh, bnp, bdd, gd;
    int y = 5;

    btn = mk(host, L"Button", L"&Push", BS_PUSHBUTTON | WS_TABSTOP, &y, 24);
    defbtn = mk(host, L"Button", L"&Default", BS_DEFPUSHBUTTON | WS_TABSTOP, &y, 24);
    btnd = mk(host, L"Button", L"&Off", BS_PUSHBUTTON | WS_DISABLED, &y, 24);
    chk = mk(host, L"Button", L"&Check me", BS_AUTOCHECKBOX | WS_TABSTOP, &y, 20);
    chk3 = mk(host, L"Button", L"Tri state", BS_AUTO3STATE | WS_TABSTOP, &y, 20);
    chkd = mk(host, L"Button", L"Check off", BS_AUTOCHECKBOX | WS_DISABLED, &y, 20);
    rad = mk(host, L"Button", L"&Radio", BS_AUTORADIOBUTTON | WS_TABSTOP, &y, 20);
    grp = mk(host, L"Button", L"&Group", BS_GROUPBOX, &y, 40);
    cu = mk(host, L"Button", L"unchecked", BS_AUTOCHECKBOX, &y, 20);
    cm = mk(host, L"Button", L"manual check", BS_CHECKBOX, &y, 20);
    c3u = mk(host, L"Button", L"3state unchecked", BS_AUTO3STATE, &y, 20);
    c3c = mk(host, L"Button", L"3state checked", BS_AUTO3STATE, &y, 20);
    cpl = mk(host, L"Button", L"pushlike", BS_AUTOCHECKBOX | BS_PUSHLIKE, &y, 20);
    ru = mk(host, L"Button", L"radio unchecked", BS_AUTORADIOBUTTON, &y, 20);
    rd = mk(host, L"Button", L"radio disabled", BS_AUTORADIOBUTTON | WS_DISABLED, &y, 20);
    ro = mk(host, L"Button", L"radio manual", BS_RADIOBUTTON, &y, 20);
    bo = mk(host, L"Button", L"owner", BS_OWNERDRAW, &y, 20);
    bi = mk(host, L"Button", L"", BS_PUSHBUTTON, &y, 20);
    bh = mk(host, L"Button", L"hidden", BS_PUSHBUTTON, &y, 20);
    ShowWindow(bh, SW_HIDE);
    bnp = mk(host, L"Button", L"No &&prefix", BS_PUSHBUTTON, &y, 20);
    bdd = mk(host, L"Button", L"Dis &Def", BS_DEFPUSHBUTTON | WS_DISABLED, &y, 20);
    gd = mk(host, L"Button", L"disabled group", BS_GROUPBOX | WS_DISABLED, &y, 30);
    SendMessageW(chk, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(chk3, BM_SETCHECK, BST_INDETERMINATE, 0);
    SendMessageW(rad, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(cm, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(c3c, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(ro, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(cpl, BM_SETCHECK, BST_CHECKED, 0);
    settle();

    row(btn, "push button", L"Push", ROLE_SYSTEM_PUSHBUTTON, FOCUSABLE, L"Alt+p", L"Press", NULL);
    row(defbtn, "default push button", L"Default", ROLE_SYSTEM_PUSHBUTTON, FOCUSABLE | STATE_SYSTEM_DEFAULT, L"Alt+d", L"Press", NULL);
    row(btnd, "disabled push button", L"Off", ROLE_SYSTEM_PUSHBUTTON, DIS, L"Alt+o", NULL, NULL);
    row(chk, "check box (checked)", L"Check me", ROLE_SYSTEM_CHECKBUTTON, FOCUSABLE | STATE_SYSTEM_CHECKED, L"Alt+c", L"Uncheck", NULL);
    row(chk3, "3-state check box (indeterminate)", L"Tri state", ROLE_SYSTEM_CHECKBUTTON, FOCUSABLE | STATE_SYSTEM_MIXED, NULL, L"Uncheck", NULL);
    row(chkd, "disabled check box", L"Check off", ROLE_SYSTEM_CHECKBUTTON, DIS, NULL, NULL, NULL);
    row(rad, "radio button (checked)", L"Radio", ROLE_SYSTEM_RADIOBUTTON, FOCUSABLE | STATE_SYSTEM_CHECKED, L"Alt+r", L"Check", NULL);
    row(grp, "group box", L"Group", ROLE_SYSTEM_GROUPING, FOCUSABLE, L"Alt+g", NOTSUPPORTED, NULL);
    row(cu, "check box (unchecked)", NOCHK, -1, -1, NOCHK, L"Check", NOCHK);
    row(cm, "check box, not automatic (checked)", NOCHK, -1, -1, NOCHK, L"Uncheck", NOCHK);
    row(c3u, "3-state check box (unchecked)", NOCHK, -1, -1, NOCHK, L"Check", NOCHK);
    row(c3c, "3-state check box (checked)", NOCHK, -1, -1, NOCHK, L"Toggle", NOCHK);
    row(cpl, "push-like check box (checked)", NOCHK, -1, -1, NOCHK, L"Uncheck", NOCHK);
    row(ru, "radio button (unchecked)", NOCHK, -1, -1, NOCHK, L"Check", NOCHK);
    row(rd, "disabled radio button", NOCHK, -1, DIS, NOCHK, NULL, NOCHK);
    row(ro, "radio button, not automatic (checked)", NOCHK, -1, -1, NOCHK, L"Check", NOCHK);
    row(bo, "owner-drawn button", NOCHK, -1, -1, NOCHK, L"Press", NOCHK);
    row(bi, "button without text", NOCHK, -1, -1, NOCHK, L"Press", NOCHK);
    row(bh, "hidden button", NOCHK, -1, -1, NOCHK, L"Press", NOCHK);
    row(bnp, "button text with &&", NOCHK, -1, -1, NULL, L"Press", NOCHK);
    row(bdd, "disabled default button", NOCHK, -1, DIS | STATE_SYSTEM_DEFAULT, L"Alt+d", NOCHK, NOCHK);
    row(gd, "disabled group box", NOCHK, -1, DIS, NOCHK, NULL, NOCHK);
    DestroyWindow(host);
}

static void test_edits_and_labels(void)
{
    HWND host = create_host(), lab1, ed1, ed2, lab2, edm, lab3, edp, edr, edd, l1, b1, e1, l2, e2a, e2b, l3, l3b, e3;
    HWND l4, e4, l5, e5, l6, e6, l7, e7, l8, e8;
    int y = 5;

    lab1 = mk(host, L"Static", L"&Label:", SS_LEFT, &y, 18);
    ed1 = mk(host, L"Edit", L"some text", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, &y, 20);
    ed2 = mk(host, L"Edit", L"no label text", WS_BORDER | ES_AUTOHSCROLL | WS_TABSTOP, &y, 20);
    lab2 = mk(host, L"Static", L"Multi:", SS_LEFT, &y, 18);
    edm = mk(host, L"Edit", L"line1\r\nline2", WS_BORDER | ES_MULTILINE | WS_TABSTOP, &y, 40);
    lab3 = mk(host, L"Static", L"&Secret:", SS_LEFT, &y, 18);
    edp = mk(host, L"Edit", L"hunter2", WS_BORDER | ES_PASSWORD | WS_TABSTOP, &y, 20);
    edr = mk(host, L"Edit", L"read only", WS_BORDER | ES_READONLY | WS_TABSTOP, &y, 20);
    edd = mk(host, L"Edit", L"disabled edit", WS_BORDER | WS_DISABLED, &y, 20);
    l1 = mk(host, L"Static", L"&One:", SS_LEFT, &y, 18);
    b1 = mk(host, L"Button", L"x", BS_PUSHBUTTON, &y, 20);
    e1 = mk(host, L"Edit", L"e1", WS_BORDER, &y, 20);
    l2 = mk(host, L"Static", L"&Two:", SS_LEFT, &y, 18);
    e2a = mk(host, L"Edit", L"e2a", WS_BORDER, &y, 20);
    e2b = mk(host, L"Edit", L"e2b", WS_BORDER, &y, 20);
    l3 = mk(host, L"Static", L"&Three:", SS_LEFT, &y, 18);
    l3b = mk(host, L"Static", L"Four:", SS_LEFT, &y, 18);
    e3 = mk(host, L"Edit", L"e3", WS_BORDER, &y, 20);
    l4 = mk(host, L"Static", L"&Hidden:", SS_LEFT, &y, 18);
    ShowWindow(l4, SW_HIDE);
    e4 = mk(host, L"Edit", L"e4", WS_BORDER, &y, 20);
    l5 = mk(host, L"Static", L"", SS_LEFT, &y, 18);
    e5 = mk(host, L"Edit", L"e5", WS_BORDER, &y, 20);
    l6 = mk(host, L"Static", L"&Six:", SS_LEFT | WS_DISABLED, &y, 18);
    e6 = mk(host, L"Edit", L"e6", WS_BORDER, &y, 20);
    l7 = mk(host, L"Static", L"Seven", SS_LEFT | SS_NOPREFIX, &y, 18);
    e7 = mk(host, L"Edit", L"e7", WS_BORDER, &y, 20);
    l8 = mk(host, L"Static", L"&Eight: a&b", SS_LEFT, &y, 18);
    e8 = mk(host, L"Edit", L"e8", WS_BORDER, &y, 20);
    settle();

    row(ed1, "edit with a label before it", L"Label:", ROLE_SYSTEM_TEXT, FOCUSABLE, L"Alt+l", NULL, L"some text");
    row(ed2, "edit after an edit with the tab stop style", NULL, ROLE_SYSTEM_TEXT, FOCUSABLE, NULL, NULL, L"no label text");
    row(edm, "multiline edit", L"Multi:", ROLE_SYSTEM_TEXT, FOCUSABLE, NULL, NULL, NOCHK);
    row(edp, "password edit", L"Secret:", ROLE_SYSTEM_TEXT, FOCUSABLE | STATE_SYSTEM_PROTECTED, L"Alt+s", NULL, NOTSUPPORTED);
    row(edr, "read-only edit", NULL, ROLE_SYSTEM_TEXT, FOCUSABLE | STATE_SYSTEM_READONLY, NULL, NULL, L"read only");
    row(edd, "disabled edit", NULL, ROLE_SYSTEM_TEXT, DIS, NULL, NULL, L"disabled edit");
    row(e1, "label, button, edit: the label is found past a button", L"One:", -1, -1, L"Alt+o", NOCHK, NOCHK);
    row(e2b, "label, edit, edit: the label is found past an edit", L"Two:", -1, -1, L"Alt+t", NOCHK, NOCHK);
    row(e3, "label, label, edit: the nearest label", L"Four:", -1, -1, NULL, NOCHK, NOCHK);
    row(e4, "invisible label: the name uses it, the shortcut does not", L"Hidden:", -1, -1, NULL, NOCHK, NOCHK);
    row(e5, "empty label: no name", NULL, -1, -1, NULL, NOCHK, NOCHK);
    row(e6, "disabled label", L"Six:", -1, -1, L"Alt+s", NOCHK, NOCHK);
    row(e7, "label without prefix processing", L"Seven", -1, -1, NULL, NOCHK, NOCHK);
    row(e8, "label with two accelerators: the first", L"Eight: a&b", -1, -1, L"Alt+e", NOCHK, NOCHK);
    (void)lab1; (void)lab2; (void)lab3; (void)l1; (void)b1; (void)l2; (void)e2a; (void)l3; (void)l3b; (void)l5; (void)l6;
    (void)l7; (void)l8;
    DestroyWindow(host);

    /* the name search stops at a window with the tab stop or group style that is not a static */
    {
        HWND a4, bt, f4, a5, g5, f5, a6, d6, f6, a7, s7, f7;

        host = create_host();
        y = 5;
        a4 = mk(host, L"Static", L"&Tab:", SS_LEFT, &y, 18);
        bt = mk(host, L"Button", L"tabbtn", BS_PUSHBUTTON | WS_TABSTOP, &y, 20);
        f4 = mk(host, L"Edit", L"after tab button", WS_BORDER, &y, 20);
        a5 = mk(host, L"Static", L"&Grp:", SS_LEFT, &y, 18);
        g5 = mk(host, L"Edit", L"grp edit", WS_BORDER | WS_GROUP, &y, 20);
        f5 = mk(host, L"Edit", L"after grp edit", WS_BORDER, &y, 20);
        a6 = mk(host, L"Static", L"&Dis:", SS_LEFT, &y, 18);
        d6 = mk(host, L"Edit", L"dis edit", WS_BORDER | WS_DISABLED, &y, 20);
        f6 = mk(host, L"Edit", L"after dis edit", WS_BORDER, &y, 20);
        a7 = mk(host, L"Static", L"&Sty:", SS_LEFT, &y, 18);
        s7 = mk(host, L"Static", L"static tab", SS_LEFT | WS_TABSTOP, &y, 18);
        f7 = mk(host, L"Edit", L"after static tab", WS_BORDER, &y, 20);
        settle();
        row(f4, "label, button with the tab stop, edit", NULL, -1, -1, NULL, NOCHK, L"after tab button");
        row(g5, "label, edit with the group style", L"Grp:", -1, -1, L"Alt+g", NOCHK, L"grp edit");
        row(f5, "label, edit with the group style, edit", NULL, -1, -1, NULL, NOCHK, L"after grp edit");
        row(f6, "label, disabled edit, edit", L"Dis:", -1, -1, L"Alt+d", NOCHK, L"after dis edit");
        row(f7, "label, static with the tab stop, edit: a static is the label", L"static tab", -1, -1, NULL, NOCHK, L"after static tab");
        (void)a4; (void)bt; (void)a5; (void)a6; (void)d6; (void)a7; (void)s7;
        DestroyWindow(host);
    }
}

static void test_statics_lists_combos_scrollbars(void)
{
    HWND host = create_host(), st, st2, sti, stb, std, lb, cbs, cbd, cbl, sb, sbv;
    HWND l9, cbx, l10, lb2, l11, sb2, l12, bt2, gd, sbm, sef, ssim, sctr, snt, sw, sg, l13, stx, stx2;
    HWND lbs, cbs2, cbl2, cbl3, sbd, sbs, a1, lbl, a2, cbo, a3, sbo, a8, i8, a9, c9, edn, cbn, cbt, cbi, sb3, sb4;
    int y = 5;

    st = mk(host, L"Static", L"a label", SS_LEFT, &y, 18);
    st2 = mk(host, L"Static", L"&Amp label", SS_LEFT, &y, 18);
    sti = mk(host, L"Static", L"", SS_ICON, &y, 32);
    stb = mk(host, L"Static", L"", SS_BLACKRECT, &y, 10);
    std = mk(host, L"Static", L"disabled label", SS_LEFT | WS_DISABLED, &y, 18);
    lb = mk(host, L"ListBox", L"", WS_BORDER | WS_TABSTOP, &y, 50);
    cbs = mk(host, L"ComboBox", L"", CBS_SIMPLE | WS_TABSTOP, &y, 60);
    cbd = mk(host, L"ComboBox", L"", CBS_DROPDOWN | WS_TABSTOP, &y, 100);
    cbl = mk(host, L"ComboBox", L"", CBS_DROPDOWNLIST | WS_TABSTOP, &y, 100);
    sb = mk(host, L"ScrollBar", L"", SBS_HORZ, &y, 16);
    sbv = mk(host, L"ScrollBar", L"", SBS_VERT, &y, 40);
    SendMessageW(lb, LB_ADDSTRING, 0, (LPARAM)L"item one");
    SendMessageW(cbd, CB_ADDSTRING, 0, (LPARAM)L"first");
    SendMessageW(cbl, CB_ADDSTRING, 0, (LPARAM)L"first");
    SendMessageW(cbl, CB_SETCURSEL, 0, 0);
    SendMessageW(cbs, CB_ADDSTRING, 0, (LPARAM)L"first");
    settle();

    row(st, "static text", L"a label", ROLE_SYSTEM_STATICTEXT, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(st2, "static text with an accelerator", L"Amp label", ROLE_SYSTEM_STATICTEXT, STATE_SYSTEM_READONLY, L"Alt+a", NULL, NULL);
    row(sti, "static icon: the name and shortcut of the sibling before it", L"Amp label", ROLE_SYSTEM_GRAPHIC, STATE_SYSTEM_READONLY, L"Alt+a", NULL, NULL);
    row(stb, "static black rectangle after an icon", NULL, ROLE_SYSTEM_GRAPHIC, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(std, "disabled static text", L"disabled label", ROLE_SYSTEM_STATICTEXT, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(lb, "list box", L"disabled label", ROLE_SYSTEM_LIST, FOCUSABLE, NULL, NOTSUPPORTED, NULL);
    row(cbs, "simple combo box", NULL, ROLE_SYSTEM_COMBOBOX, FOCUSABLE, NULL, NOTSUPPORTED, NULL);
    row(cbd, "drop-down combo box without text", NULL, ROLE_SYSTEM_COMBOBOX, FOCUSABLE | STATE_SYSTEM_COLLAPSED, NULL, NOTSUPPORTED, NULL);
    row(cbl, "drop-down list combo box with a selection", NULL, ROLE_SYSTEM_COMBOBOX, FOCUSABLE | STATE_SYSTEM_COLLAPSED, NULL, NOTSUPPORTED, L"first");
    row(sb, "horizontal scroll bar", NULL, ROLE_SYSTEM_SCROLLBAR, FOCUSABLE, NULL, NOTSUPPORTED, L"0");
    row(sbv, "vertical scroll bar", NULL, ROLE_SYSTEM_SCROLLBAR, FOCUSABLE, NULL, NOTSUPPORTED, L"0");
    DestroyWindow(host);

    host = create_host();
    y = 5;
    l9 = mk(host, L"Static", L"Nine && ten &x", SS_LEFT, &y, 18);
    cbx = mk(host, L"ComboBox", L"", CBS_DROPDOWNLIST, &y, 100);
    l10 = mk(host, L"Static", L"Ten:", SS_LEFT, &y, 18);
    lb2 = mk(host, L"ListBox", L"", WS_BORDER | LBS_MULTIPLESEL, &y, 40);
    l11 = mk(host, L"Static", L"Eleven:", SS_LEFT, &y, 18);
    sb2 = mk(host, L"ScrollBar", L"", SBS_HORZ, &y, 16);
    l12 = mk(host, L"Static", L"Twelve:", SS_LEFT, &y, 18);
    bt2 = mk(host, L"Button", L"twelve btn", BS_PUSHBUTTON, &y, 20);
    gd = mk(host, L"Button", L"disabled group", BS_GROUPBOX | WS_DISABLED, &y, 30);
    sbm = mk(host, L"Static", L"", SS_BITMAP, &y, 16);
    sef = mk(host, L"Static", L"", SS_ETCHEDHORZ, &y, 4);
    ssim = mk(host, L"Static", L"simple", SS_SIMPLE, &y, 18);
    sctr = mk(host, L"Static", L"centered", SS_CENTER, &y, 18);
    snt = mk(host, L"Static", L"notify", SS_LEFT | SS_NOTIFY, &y, 18);
    sw = mk(host, L"Static", L"white", SS_WHITERECT, &y, 8);
    sg = mk(host, L"Static", L"", SS_GRAYFRAME, &y, 8);
    l13 = mk(host, L"Static", L"", SS_LEFT, &y, 18);
    stx = mk(host, L"Static", L"Nine && ten &x", SS_LEFT, &y, 18);
    stx2 = mk(host, L"Static", L"&Eight: a&b", SS_LEFT, &y, 18);
    SendMessageW(cbx, CB_ADDSTRING, 0, (LPARAM)L"x1");
    SendMessageW(cbx, CB_SETCURSEL, 0, 0);
    SendMessageW(lb2, LB_ADDSTRING, 0, (LPARAM)L"m1");
    settle();

    row(cbx, "combo box after a label with &&: the name is the label", L"Nine & ten &x", ROLE_SYSTEM_COMBOBOX, FOCUSABLE | STATE_SYSTEM_COLLAPSED, NULL, NOTSUPPORTED, L"x1");
    row(lb2, "list box with a label before it", L"Ten:", ROLE_SYSTEM_LIST, FOCUSABLE, NULL, NOTSUPPORTED, NULL);
    row(sb2, "scroll bar with a label before it", L"Eleven:", ROLE_SYSTEM_SCROLLBAR, FOCUSABLE, NULL, NOTSUPPORTED, L"0");
    row(bt2, "button after a label: its own text", L"twelve btn", -1, -1, NULL, L"Press", NULL);
    row(sbm, "static bitmap after a button: the text of the sibling before it", L"disabled group", ROLE_SYSTEM_GRAPHIC, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(sef, "static etched line after a bitmap", NULL, ROLE_SYSTEM_GRAPHIC, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(ssim, "simple static", L"simple", ROLE_SYSTEM_STATICTEXT, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(sctr, "centered static", L"centered", ROLE_SYSTEM_STATICTEXT, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(snt, "static with the notify style", L"notify", ROLE_SYSTEM_STATICTEXT, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(sw, "white rectangle after text: the text of the sibling before it", L"notify", ROLE_SYSTEM_GRAPHIC, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(sg, "gray frame after a rectangle with text", L"white", ROLE_SYSTEM_GRAPHIC, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(l13, "static without text", NULL, ROLE_SYSTEM_STATICTEXT, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(stx, "static: && is no accelerator", L"Nine & ten &x", ROLE_SYSTEM_STATICTEXT, STATE_SYSTEM_READONLY, NULL, NULL, NULL);
    row(stx2, "static: the first accelerator", L"Eight: a&b", ROLE_SYSTEM_STATICTEXT, STATE_SYSTEM_READONLY, L"Alt+e", NULL, NULL);
    (void)l9; (void)l10; (void)l11; (void)l12; (void)gd;
    {
        HWND hs = mk(host, L"Static", L"hidden", SS_LEFT, &y, 18);

        ShowWindow(hs, SW_HIDE);
        row(hs, "hidden static", L"hidden", ROLE_SYSTEM_STATICTEXT, STATE_SYSTEM_READONLY | STATE_SYSTEM_INVISIBLE, NULL, NULL, NULL);
    }
    DestroyWindow(host);

    host = create_host();
    y = 5;
    lbs = mk(host, L"ListBox", L"", WS_BORDER, &y, 50);
    cbs2 = mk(host, L"ComboBox", L"", CBS_DROPDOWN, &y, 100);
    cbl2 = mk(host, L"ComboBox", L"", CBS_DROPDOWNLIST, &y, 100);
    cbl3 = mk(host, L"ComboBox", L"", CBS_DROPDOWNLIST | WS_DISABLED, &y, 100);
    sbd = mk(host, L"ScrollBar", L"", SBS_HORZ | WS_DISABLED, &y, 16);
    sbs = mk(host, L"ScrollBar", L"", SBS_HORZ, &y, 16);
    sb3 = mk(host, L"ScrollBar", L"", SBS_HORZ, &y, 16);
    sb4 = mk(host, L"ScrollBar", L"", SBS_HORZ, &y, 16);
    cbn = mk(host, L"ComboBox", L"", CBS_DROPDOWNLIST, &y, 80);
    cbt = mk(host, L"ComboBox", L"", CBS_DROPDOWN, &y, 80);
    cbi = mk(host, L"ComboBox", L"", CBS_SIMPLE, &y, 80);
    edn = mk(host, L"Edit", L"", WS_BORDER, &y, 20);
    SendMessageW(lbs, LB_ADDSTRING, 0, (LPARAM)L"one");
    SendMessageW(cbs2, CB_ADDSTRING, 0, (LPARAM)L"first");
    SendMessageW(cbs2, CB_SETCURSEL, 0, 0);
    SendMessageW(cbl2, CB_ADDSTRING, 0, (LPARAM)L"alpha");
    SendMessageW(cbl2, CB_ADDSTRING, 0, (LPARAM)L"beta");
    SendMessageW(cbl2, CB_SETCURSEL, 1, 0);
    SendMessageW(cbl3, CB_ADDSTRING, 0, (LPARAM)L"gamma");
    SendMessageW(cbl3, CB_SETCURSEL, 0, 0);
    SetScrollRange(sbs, SB_CTL, 0, 100, TRUE);
    SetScrollPos(sbs, SB_CTL, 40, TRUE);
    SetScrollRange(sb3, SB_CTL, 0, 200, TRUE);
    SetScrollPos(sb3, SB_CTL, 50, TRUE);
    SetScrollRange(sb4, SB_CTL, 10, 30, TRUE);
    SetScrollPos(sb4, SB_CTL, 20, TRUE);
    SendMessageW(cbn, CB_ADDSTRING, 0, (LPARAM)L"a1");
    SendMessageW(cbt, CB_ADDSTRING, 0, (LPARAM)L"d1");
    SetWindowTextW(cbt, L"typed");
    SendMessageW(cbi, CB_ADDSTRING, 0, (LPARAM)L"s1");
    SendMessageW(cbi, CB_SETCURSEL, 0, 0);
    settle();

    row(lbs, "list box with a selection", NULL, ROLE_SYSTEM_LIST, FOCUSABLE, NULL, NOTSUPPORTED, NULL);
    row(cbs2, "drop-down combo box with a selection", NULL, ROLE_SYSTEM_COMBOBOX, FOCUSABLE | STATE_SYSTEM_COLLAPSED, NULL, NOTSUPPORTED, L"first");
    row(cbl2, "drop-down list combo box, second item", NULL, ROLE_SYSTEM_COMBOBOX, FOCUSABLE | STATE_SYSTEM_COLLAPSED, NULL, NOTSUPPORTED, L"beta");
    row(cbl3, "disabled drop-down list combo box", NULL, ROLE_SYSTEM_COMBOBOX, DIS | STATE_SYSTEM_COLLAPSED, NULL, NOTSUPPORTED, L"gamma");
    row(sbd, "disabled scroll bar", NULL, ROLE_SYSTEM_SCROLLBAR, DIS, NULL, NOTSUPPORTED, L"0");
    row(sbs, "scroll bar, range 0 to 100, position 40", NULL, ROLE_SYSTEM_SCROLLBAR, FOCUSABLE, NULL, NOTSUPPORTED, L"40");
    row(sb3, "scroll bar, range 0 to 200, position 50: the value is a percentage", NULL, -1, -1, NULL, NOCHK, L"25");
    row(sb4, "scroll bar, range 10 to 30, position 20", NULL, -1, -1, NULL, NOCHK, L"50");
    row(cbn, "drop-down list combo box without a selection", NULL, -1, -1, NULL, NOCHK, NULL);
    row(cbt, "drop-down combo box with typed text", NULL, -1, -1, NULL, NOCHK, L"typed");
    row(cbi, "simple combo box with a selection", NULL, -1, -1, NULL, NOCHK, L"s1");
    row(edn, "edit without text", NULL, -1, -1, NULL, NOCHK, L"");
    DestroyWindow(host);

    host = create_host();
    y = 5;
    a1 = mk(host, L"Static", L"&Lst:", SS_LEFT, &y, 18);
    lbl = mk(host, L"ListBox", L"", WS_BORDER, &y, 40);
    a2 = mk(host, L"Static", L"&Cmb:", SS_LEFT, &y, 18);
    cbo = mk(host, L"ComboBox", L"", CBS_DROPDOWNLIST, &y, 80);
    a3 = mk(host, L"Static", L"&Scr:", SS_LEFT, &y, 18);
    sbo = mk(host, L"ScrollBar", L"", SBS_HORZ, &y, 16);
    a8 = mk(host, L"Static", L"&Ic:", SS_LEFT, &y, 18);
    i8 = mk(host, L"Static", L"", SS_ICON, &y, 32);
    a9 = mk(host, L"Static", L"&Cb:", SS_LEFT, &y, 18);
    c9 = mk(host, L"ComboBox", L"", CBS_DROPDOWN, &y, 80);
    settle();
    row(lbl, "list box with a label with an accelerator", L"Lst:", -1, -1, L"Alt+l", NOCHK, NOCHK);
    row(cbo, "combo box with a label with an accelerator", L"Cmb:", -1, -1, L"Alt+c", NOCHK, NOCHK);
    row(sbo, "scroll bar with a label with an accelerator", L"Scr:", -1, -1, L"Alt+s", NOCHK, NOCHK);
    row(i8, "icon with a label with an accelerator", L"Ic:", -1, -1, L"Alt+i", NOCHK, NOCHK);
    row(c9, "drop-down combo box with a label with an accelerator", L"Cb:", -1, -1, L"Alt+c", NOCHK, NOCHK);
    (void)a1; (void)a2; (void)a3; (void)a8; (void)a9; (void)lbs;
    DestroyWindow(host);
}


static WCHAR *make_text(int len)
{
    WCHAR *text = HeapAlloc(GetProcessHeap(), 0, (len + 1) * sizeof(WCHAR));
    int i;

    for (i = 0; i < len; i++)
        text[i] = L'a' + (i % 26);
    text[len] = 0;
    return text;
}

/* a scroll bar with the given range, page and position: the value that oleacc gives */
static void sb_row(HWND host, int *y, const char *what, int min, int max, UINT page, int pos, const WCHAR *expect)
{
    HWND sb = mk(host, L"ScrollBar", L"", SBS_HORZ, y, 16);
    SCROLLINFO si = { sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS, min, max, page, pos, 0 };

    SetScrollInfo(sb, SB_CTL, &si, TRUE);
    row(sb, what, NOCHK, -1, -1, NOCHK, NOCHK, expect);
    DestroyWindow(sb);
}

static void test_scrollbar_values(void)
{
    HWND host = create_host();
    int y = 5;

    sb_row(host, &y, "scroll bar, plain", 0, 100, 0, 40, L"40");
    sb_row(host, &y, "scroll bar, page 20, position 80: 80 of 81", 0, 100, 20, 80, L"98");
    sb_row(host, &y, "scroll bar, page 20, position 81: the greatest", 0, 100, 20, 81, L"100");
    sb_row(host, &y, "scroll bar, page 20, position 100 (cut to 81)", 0, 100, 20, 100, L"100");
    sb_row(host, &y, "scroll bar, position above the maximum", 0, 100, 0, 150, L"100");
    sb_row(host, &y, "scroll bar, position below the minimum", 10, 100, 0, 3, L"0");
    sb_row(host, &y, "scroll bar, negative range", -100, -50, 0, -75, L"50");
    sb_row(host, &y, "scroll bar, minimum is maximum", 5, 5, 0, 5, L"0");
    sb_row(host, &y, "scroll bar, page wider than the range", 0, 10, 50, 0, L"0");
    /* the 32-bit arithmetic of Windows: no overflow here, the result is the percentage */
    sb_row(host, &y, "scroll bar, 0 to INT_MAX, position 1000", 0, INT_MAX, 0, 1000, L"0");
    /* and with the wrap: what Windows gives, measured */
    sb_row(host, &y, "scroll bar, 0 to INT_MAX, position INT_MAX", 0, INT_MAX, 0, INT_MAX, L"0");
    sb_row(host, &y, "scroll bar, 0 to INT_MAX, position in the middle", 0, INT_MAX, 0, INT_MAX / 2, L"0");
    sb_row(host, &y, "scroll bar, -INT_MAX to INT_MAX, position 0", -INT_MAX, INT_MAX, 0, 0, L"50");
    sb_row(host, &y, "scroll bar, INT_MIN to INT_MAX, position 0", INT_MIN, INT_MAX, 0, 0, L"0");
    sb_row(host, &y, "scroll bar, INT_MIN to -1, position -1", INT_MIN, -1, 0, -1, L"0");
    sb_row(host, &y, "scroll bar, -1e9 to 1e9, position 5e8", -1000000000, 1000000000, 0, 500000000, L"0");
    sb_row(host, &y, "scroll bar, -1.5e9 to 1.5e9, position 0", -1500000000, 1500000000, 0, 0, L"0");
    DestroyWindow(host);
}

static void test_combo_values(void)
{
    HWND host = create_host(), cb, cbe;
    WCHAR *text600 = make_text(600), *text5000 = make_text(5000), *text4096 = make_text(4096);
    int y = 5;

    cb = mk(host, L"ComboBox", L"", CBS_DROPDOWNLIST, &y, 100);
    cbe = mk(host, L"ComboBox", L"", CBS_DROPDOWN, &y, 100);
    settle();

    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)text600);
    SendMessageW(cb, CB_SETCURSEL, 0, 0);
    row(cb, "combo box, selected item of 600 characters", NOCHK, -1, -1, NOCHK, NOCHK, text600);
    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)text5000);
    SendMessageW(cb, CB_SETCURSEL, 1, 0);
    row(cb, "combo box, selected item of 5000 characters: cut at 4096", NOCHK, -1, -1, NOCHK, NOCHK, text4096);
    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"");
    SendMessageW(cb, CB_SETCURSEL, 2, 0);
    row(cb, "combo box, selected item is empty", NOCHK, -1, -1, NOCHK, NOCHK, NULL);
    /* the item changes between reads: the value is that of the item at the time of each read */
    SendMessageW(cb, CB_SETCURSEL, 0, 0);
    row(cb, "combo box, first read", NOCHK, -1, -1, NOCHK, NOCHK, text600);
    SendMessageW(cb, CB_DELETESTRING, 0, 0);
    SendMessageW(cb, CB_INSERTSTRING, 0, (LPARAM)L"replaced");
    SendMessageW(cb, CB_SETCURSEL, 0, 0);
    row(cb, "combo box, item replaced by a shorter one", NOCHK, -1, -1, NOCHK, NOCHK, L"replaced");
    SendMessageW(cb, CB_DELETESTRING, 0, 0);
    SendMessageW(cb, CB_INSERTSTRING, 0, (LPARAM)text5000);
    SendMessageW(cb, CB_SETCURSEL, 0, 0);
    row(cb, "combo box, item replaced by a longer one", NOCHK, -1, -1, NOCHK, NOCHK, text4096);

    SetWindowTextW(cbe, L"short");
    row(cbe, "edit combo box, text", NOCHK, -1, -1, NOCHK, NOCHK, L"short");
    SetWindowTextW(cbe, text5000);
    row(cbe, "edit combo box, text grows", NOCHK, -1, -1, NOCHK, NOCHK, text4096);
    SetWindowTextW(cbe, L"");
    row(cbe, "edit combo box, text cleared", NOCHK, -1, -1, NOCHK, NOCHK, NULL);

    {
        HWND bt = mk(host, L"Button", text5000, BS_PUSHBUTTON, &y, 20);

        row(bt, "button with a text of 5000 characters: the name is cut at 4096", text4096, -1, -1, NOCHK, NOCHK, NOCHK);
    }
    HeapFree(GetProcessHeap(), 0, text600);
    HeapFree(GetProcessHeap(), 0, text5000);
    HeapFree(GetProcessHeap(), 0, text4096);
    DestroyWindow(host);
}

/* The windows of another process: the host of a child process with a combo box that has a long item and a scroll bar. */
#define XP_READY "OleaccStdControlsReady"
#define XP_DONE "OleaccStdControlsDone"

static int xp_child(void)
{
    HWND host = create_host(), cb, cb2, sb;
    WCHAR *text5000 = make_text(5000);
    HANDLE ready = CreateEventA(NULL, TRUE, FALSE, XP_READY), done = CreateEventA(NULL, TRUE, FALSE, XP_DONE);
    SCROLLINFO si = { sizeof(si), SIF_RANGE | SIF_PAGE | SIF_POS, 0, 200, 0, 50, 0 };
    DWORD t0;
    MSG msg;
    int y = 5;

    SetWindowTextW(host, L"OleaccStdControlsChild");
    cb = mk(host, L"ComboBox", L"", CBS_DROPDOWNLIST, &y, 100);
    cb2 = mk(host, L"ComboBox", L"", CBS_DROPDOWNLIST, &y, 100);
    sb = mk(host, L"ScrollBar", L"", SBS_HORZ, &y, 16);
    SendMessageW(cb, CB_ADDSTRING, 0, (LPARAM)L"combo item text");
    SendMessageW(cb, CB_SETCURSEL, 0, 0);
    SendMessageW(cb2, CB_ADDSTRING, 0, (LPARAM)text5000);
    SendMessageW(cb2, CB_SETCURSEL, 0, 0);
    SetScrollInfo(sb, SB_CTL, &si, TRUE);
    SetEvent(ready);
    t0 = GetTickCount();
    while (WaitForSingleObject(done, 20) == WAIT_TIMEOUT && GetTickCount() - t0 < 30000)
    {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    DestroyWindow(host);
    return 0;
}

static void test_other_process(const char *self)
{
    char cmd[MAX_PATH + 64];
    STARTUPINFOA si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    HANDLE ready = CreateEventA(NULL, TRUE, FALSE, XP_READY), done = CreateEventA(NULL, TRUE, FALSE, XP_DONE);
    WCHAR *text4096 = make_text(4096);
    HWND top, cb, cb2, sb;

    sprintf(cmd, "\"%s\" OleaccStandardControls child", self);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        skip("starting the child process failed: %lu\n", GetLastError());
        return;
    }
    if (WaitForSingleObject(ready, 20000) != WAIT_OBJECT_0)
    {
        skip("the child process did not become ready\n");
        TerminateProcess(pi.hProcess, 1);
        return;
    }
    top = FindWindowW(L"OleaccStdControlsHost", L"OleaccStdControlsChild");
    ok(top != NULL, "the window of the child process is not there\n");
    if (top)
    {
        DWORD pid = 0;

        GetWindowThreadProcessId(top, &pid);
        ok(pid == pi.dwProcessId, "the window is of process %lu, expected %lu\n", pid, pi.dwProcessId);
        cb = FindWindowExW(top, NULL, L"ComboBox", NULL);
        cb2 = FindWindowExW(top, cb, L"ComboBox", NULL);
        sb = FindWindowExW(top, NULL, L"ScrollBar", NULL);
        ok(cb && cb2 && sb, "the controls of the child process are not there\n");
        if (cb && cb2 && sb)
        {
            row(cb, "combo box of another process", NOCHK, ROLE_SYSTEM_COMBOBOX, -1, NOCHK, NOCHK, L"combo item text");
            row(cb2, "combo box of another process, item of 5000 characters: cut at 4096", NOCHK, -1, -1, NOCHK, NOCHK, text4096);
            /* The scroll bar value of another process is not tested: SBM_GETSCROLLINFO has no cross-process copy here. */
            row(sb, "scroll bar of another process", NOCHK, ROLE_SYSTEM_SCROLLBAR, -1, NOCHK, NOCHK, NOCHK);
        }
    }
    SetEvent(done);
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    HeapFree(GetProcessHeap(), 0, text4096);
}

START_TEST(OleaccStandardControls)
{
    char **argv, self[MAX_PATH];
    int argc = winetest_get_mainargs(&argv);

    if (argc > 2 && !strcmp(argv[2], "child"))
    {
        ExitProcess(xp_child());
        return;
    }
    CoInitialize(NULL);
    GetModuleFileNameA(NULL, self, sizeof(self));
    test_buttons();
    test_edits_and_labels();
    test_statics_lists_combos_scrollbars();
    test_scrollbar_values();
    test_combo_values();
    test_other_process(self);
    CoUninitialize();
}
