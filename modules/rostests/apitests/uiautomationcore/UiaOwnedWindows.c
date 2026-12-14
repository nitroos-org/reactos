/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for where owned top-level windows are in the UI Automation tree
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 with a message box, a modeless owned dialog, an owned tool window, an owned window of a hidden
 * owner and an owner that is minimized, through the native COM client and System.Windows.Automation (same answers):
 * - a visible owned top-level window is a child of its owner, not of the desktop; in every view (raw, control, content)
 *   its parent is the owner;
 * - the owned windows come first among the children of the owner, the topmost one first, then the child windows;
 * - an owned window whose owner is not visible is a child of the desktop and has the desktop as its parent;
 * - the owned windows of a minimized owner are not visible: they are in no list, their parent is still the owner.
 * Windows lists one more element without a window handle (the title bar) after the child windows of a caption window;
 * only the elements that have a window handle are compared here.
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>
#include <oleacc.h>
#include <initguid.h>
#include <uiautomation.h>

static IUIAutomation *ui;

#define MAXH 32

/* the window handles of the children of an element, FirstChild/NextSibling of a walker; elements without a handle are skipped */
static int walk_children(IUIAutomationTreeWalker *w, IUIAutomationElement *e, HWND *out)
{
    IUIAutomationElement *c = NULL, *nx;
    int n = 0, guard = 0;

    IUIAutomationTreeWalker_GetFirstChildElement(w, e, &c);
    while (c && guard++ < 2000)
    {
        UIA_HWND h = NULL;

        IUIAutomationElement_get_CurrentNativeWindowHandle(c, &h);
        if (h && n < MAXH)
            out[n++] = (HWND)h;
        nx = NULL;
        IUIAutomationTreeWalker_GetNextSiblingElement(w, c, &nx);
        IUIAutomationElement_Release(c);
        c = nx;
    }
    return n;
}

static int find_children(IUIAutomationElement *e, HWND *out)
{
    IUIAutomationCondition *cond = NULL;
    IUIAutomationElementArray *arr = NULL;
    int len = 0, n = 0, i;

    IUIAutomation_CreateTrueCondition(ui, &cond);
    if (SUCCEEDED(IUIAutomationElement_FindAll(e, TreeScope_Children, cond, &arr)) && arr)
    {
        IUIAutomationElementArray_get_Length(arr, &len);
        for (i = 0; i < len; i++)
        {
            IUIAutomationElement *c = NULL;
            UIA_HWND h = NULL;

            if (SUCCEEDED(IUIAutomationElementArray_GetElement(arr, i, &c)) && c)
            {
                IUIAutomationElement_get_CurrentNativeWindowHandle(c, &h);
                if (h && n < MAXH)
                    out[n++] = (HWND)h;
                IUIAutomationElement_Release(c);
            }
        }
        IUIAutomationElementArray_Release(arr);
    }
    IUIAutomationCondition_Release(cond);
    return n;
}

static int index_of(HWND *list, int n, HWND h)
{
    int i;

    for (i = 0; i < n; i++)
        if (list[i] == h)
            return i;
    return -1;
}

static void check_list(const char *what, HWND *got, int n, HWND *want, int nwant)
{
    int i;
    BOOL same = n == nwant;

    for (i = 0; same && i < n; i++)
        same = got[i] == want[i];
    ok(same, "%s: %d windows (first %p), expected %d (first %p)\n", what, n, n ? got[0] : NULL, nwant, nwant ? want[0] : NULL);
    if (!same)
        for (i = 0; i < n || i < nwant; i++)
            trace("  %s [%d]: got %p, expected %p\n", what, i, i < n ? got[i] : NULL, i < nwant ? want[i] : NULL);
}

static BOOL is_element_of(IUIAutomationElement *e, HWND hwnd)
{
    UIA_HWND h = NULL;

    return e && SUCCEEDED(IUIAutomationElement_get_CurrentNativeWindowHandle(e, &h)) && (HWND)h == hwnd;
}

/* the parent of hwnd in the three views must be parent */
static void check_parent(const char *what, HWND hwnd, HWND parent)
{
    IUIAutomationElement *e = NULL, *p;
    IUIAutomationTreeWalker *walkers[3] = {0};
    static const char *names[3] = { "raw", "control", "content" };
    int i;

    if (FAILED(IUIAutomation_ElementFromHandle(ui, (UIA_HWND)hwnd, &e)) || !e)
    {
        ok(0, "%s: no element\n", what);
        return;
    }
    IUIAutomation_get_RawViewWalker(ui, &walkers[0]);
    IUIAutomation_get_ControlViewWalker(ui, &walkers[1]);
    IUIAutomation_get_ContentViewWalker(ui, &walkers[2]);
    for (i = 0; i < 3; i++)
    {
        ok(walkers[i] != NULL, "%s: no %s view walker\n", what, names[i]);
        if (!walkers[i])
            continue;
        p = NULL;
        IUIAutomationTreeWalker_GetParentElement(walkers[i], e, &p);
        if (parent == GetDesktopWindow())
        {
            IUIAutomationElement *root = NULL;
            BOOL same = FALSE;

            IUIAutomation_GetRootElement(ui, &root);
            if (p && root)
                IUIAutomation_CompareElements(ui, p, root, &same);
            if (p && !same && is_element_of(p, GetDesktopWindow()))
                same = TRUE;
            ok(same, "%s: the parent in the %s view is not the desktop\n", what, names[i]);
            if (root)
                IUIAutomationElement_Release(root);
        }
        else
            ok(is_element_of(p, parent), "%s: the parent in the %s view is not the owner %p\n", what, names[i], parent);
        if (p)
            IUIAutomationElement_Release(p);
        IUIAutomationTreeWalker_Release(walkers[i]);
    }
    IUIAutomationElement_Release(e);
}

/* the sibling of hwnd with a window handle: skips the elements that have none */
static HWND sibling_of(HWND hwnd, BOOL next)
{
    IUIAutomationTreeWalker *w = NULL;
    IUIAutomationElement *e = NULL, *s = NULL, *n;
    HWND ret = NULL;
    int guard = 0;

    IUIAutomation_get_RawViewWalker(ui, &w);
    IUIAutomation_ElementFromHandle(ui, (UIA_HWND)hwnd, &e);
    if (e)
    {
        if (next)
            IUIAutomationTreeWalker_GetNextSiblingElement(w, e, &s);
        else
            IUIAutomationTreeWalker_GetPreviousSiblingElement(w, e, &s);
        while (s && guard++ < 100)
        {
            UIA_HWND h = NULL;

            IUIAutomationElement_get_CurrentNativeWindowHandle(s, &h);
            if (h)
            {
                ret = (HWND)h;
                break;
            }
            n = NULL;
            if (next)
                IUIAutomationTreeWalker_GetNextSiblingElement(w, s, &n);
            else
                IUIAutomationTreeWalker_GetPreviousSiblingElement(w, s, &n);
            IUIAutomationElement_Release(s);
            s = n;
        }
        if (s)
            IUIAutomationElement_Release(s);
        IUIAutomationElement_Release(e);
    }
    IUIAutomationTreeWalker_Release(w);
    return ret;
}

/* the visible children of a window or of the desktop that the test knows: the expected children lists */
static void check_children(const char *what, IUIAutomationElement *e, HWND *want, int nwant)
{
    HWND got[MAXH];
    IUIAutomationTreeWalker *w[3] = {0};
    static const char *names[3] = { "raw", "control", "content" };
    char buf[64];
    int i, n;

    IUIAutomation_get_RawViewWalker(ui, &w[0]);
    IUIAutomation_get_ControlViewWalker(ui, &w[1]);
    IUIAutomation_get_ContentViewWalker(ui, &w[2]);
    for (i = 0; i < 3; i++)
    {
        ok(w[i] != NULL, "%s: no %s view walker\n", what, names[i]);
        if (!w[i])
            continue;
        n = walk_children(w[i], e, got);
        sprintf(buf, "%s, %s walker", what, names[i]);
        check_list(buf, got, n, want, nwant);
        IUIAutomationTreeWalker_Release(w[i]);
    }
    n = find_children(e, got);
    sprintf(buf, "%s, FindAll(Children)", what);
    check_list(buf, got, n, want, nwant);
}

/* the windows of the test that the desktop lists, in its order, filtered to the given ones */
static int desktop_filtered(HWND *known, int nknown, HWND *out)
{
    IUIAutomationElement *root = NULL;
    HWND all[MAXH * 4];
    IUIAutomationTreeWalker *w = NULL;
    IUIAutomationElement *c = NULL, *nx;
    int n = 0, guard = 0;

    IUIAutomation_GetRootElement(ui, &root);
    IUIAutomation_get_RawViewWalker(ui, &w);
    IUIAutomationTreeWalker_GetFirstChildElement(w, root, &c);
    while (c && guard++ < 4000)
    {
        UIA_HWND h = NULL;

        IUIAutomationElement_get_CurrentNativeWindowHandle(c, &h);
        if (h && index_of(known, nknown, (HWND)h) >= 0 && n < MAXH)
            all[n++] = (HWND)h;
        nx = NULL;
        IUIAutomationTreeWalker_GetNextSiblingElement(w, c, &nx);
        IUIAutomationElement_Release(c);
        c = nx;
    }
    memcpy(out, all, n * sizeof(HWND));
    IUIAutomationTreeWalker_Release(w);
    IUIAutomationElement_Release(root);
    return n;
}

/* the known windows in the z-order of the desktop that are top-level and not owned by a visible window */
static int zorder_filtered(HWND *known, int nknown, HWND *out)
{
    HWND cur;
    int n = 0;

    for (cur = GetWindow(GetDesktopWindow(), GW_CHILD); cur; cur = GetWindow(cur, GW_HWNDNEXT))
    {
        HWND owner = GetWindow(cur, GW_OWNER);

        if (index_of(known, nknown, cur) >= 0 && IsWindowVisible(cur) && !(owner && IsWindowVisible(owner)))
            out[n++] = cur;
    }
    return n;
}

/* the owner's thread has to take messages while a message box of another thread is created and closed */
static void pump(DWORD ms)
{
    DWORD end = GetTickCount() + ms;
    MSG msg;

    do
    {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        Sleep(10);
    } while ((LONG)(end - GetTickCount()) > 0);
}

static DWORD WINAPI message_box_thread(LPVOID arg)
{
    MessageBoxA((HWND)arg, "UiaOwnedWindows", "UiaOwnedWindowsBox", MB_OK);
    return 0;
}

START_TEST(UiaOwnedWindows)
{
    HWND a, c1, d, t, h, o2, mb = NULL, known[8], want[8], z[8];
    IUIAutomationElement *ea = NULL, *eh = NULL;
    HANDLE thread;
    int n, i;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&ui);
    ok(hr == S_OK, "CoCreateInstance %#lx\n", hr);
    if (FAILED(hr)) { CoUninitialize(); return; }

    a = CreateWindowA("STATIC", "UiaOwnerA", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 500, 400, NULL, NULL, NULL, NULL);
    c1 = CreateWindowA("STATIC", "child", WS_CHILD | WS_VISIBLE, 10, 10, 80, 30, a, NULL, NULL, NULL);
    d = CreateWindowA("STATIC", "UiaDialogD", WS_POPUP | WS_CAPTION | WS_VISIBLE, 150, 170, 250, 150, a, NULL, NULL, NULL);
    t = CreateWindowExA(WS_EX_TOOLWINDOW, "STATIC", "UiaToolT", WS_POPUP | WS_CAPTION | WS_VISIBLE, 700, 150, 200, 100, a, NULL, NULL, NULL);
    h = CreateWindowA("STATIC", "UiaHiddenH", WS_OVERLAPPEDWINDOW, 300, 300, 300, 200, NULL, NULL, NULL, NULL);
    o2 = CreateWindowA("STATIC", "UiaOwnedO2", WS_POPUP | WS_CAPTION | WS_VISIBLE, 700, 400, 200, 100, h, NULL, NULL, NULL);
    ok(a && c1 && d && t && h && o2, "windows %p %p %p %p %p %p\n", a, c1, d, t, h, o2);
    ok(IsWindowVisible(o2) && !IsWindowVisible(h), "visibility of the owned window %d, of its owner %d\n", IsWindowVisible(o2), IsWindowVisible(h));
    known[0] = a; known[1] = d; known[2] = t; known[3] = h; known[4] = o2;

    IUIAutomation_ElementFromHandle(ui, (UIA_HWND)a, &ea);
    IUIAutomation_ElementFromHandle(ui, (UIA_HWND)h, &eh);
    ok(ea && eh, "elements %p %p\n", ea, eh);
    if (!ea || !eh)
        goto done;

    /* the owner lists its owned windows first (topmost first), then its child windows */
    want[0] = t; want[1] = d; want[2] = c1;
    check_children("owner with a dialog and a tool window", ea, want, 3);
    check_parent("dialog", d, a);
    check_parent("tool window", t, a);
    ok(sibling_of(t, FALSE) == NULL, "the topmost owned window has a previous sibling %p\n", sibling_of(t, FALSE));
    ok(sibling_of(t, TRUE) == d, "next sibling of the tool window %p, expected %p\n", sibling_of(t, TRUE), d);
    ok(sibling_of(d, FALSE) == t, "previous sibling of the dialog %p, expected %p\n", sibling_of(d, FALSE), t);
    ok(sibling_of(d, TRUE) == c1, "next sibling of the dialog %p, expected the child window %p\n", sibling_of(d, TRUE), c1);
    ok(sibling_of(c1, FALSE) == d, "previous sibling of the child window %p, expected the last owned window %p\n", sibling_of(c1, FALSE), d);

    /* the hidden owner lists nothing; its owned window is a child of the desktop */
    check_children("hidden owner", eh, want, 0);
    check_parent("window of a hidden owner", o2, GetDesktopWindow());
    n = desktop_filtered(known, 5, want);
    i = zorder_filtered(known, 5, z);
    ok(index_of(want, n, d) < 0 && index_of(want, n, t) < 0, "the desktop lists an owned window of a visible owner\n");
    ok(index_of(want, n, a) >= 0 && index_of(want, n, o2) >= 0, "the desktop does not list the owner %d and the owned window of the hidden owner %d\n",
       index_of(want, n, a), index_of(want, n, o2));
    check_list("desktop children in z-order", want, n, z, i);

    /* a message box of the owner (own thread: it is modal) is the first child of the owner */
    thread = CreateThread(NULL, 0, message_box_thread, a, 0, NULL);
    for (i = 0; i < 100 && !mb; i++)
    {
        pump(50);
        mb = FindWindowA("#32770", "UiaOwnedWindowsBox");
    }
    ok(!!mb, "the message box did not come up\n");
    if (mb)
    {
        pump(300);
        known[5] = mb;
        want[0] = mb; want[1] = t; want[2] = d; want[3] = c1;
        check_children("owner with a message box", ea, want, 4);
        check_parent("message box", mb, a);
        ok(sibling_of(mb, FALSE) == NULL, "the message box has a previous sibling %p\n", sibling_of(mb, FALSE));
        ok(sibling_of(mb, TRUE) == t, "next sibling of the message box %p, expected %p\n", sibling_of(mb, TRUE), t);
        n = desktop_filtered(known, 6, want);
        ok(index_of(want, n, mb) < 0, "the desktop lists the message box\n");
        PostMessageA(mb, WM_CLOSE, 0, 0);
    }
    for (i = 0; i < 200 && WaitForSingleObject(thread, 0) != WAIT_OBJECT_0; i++)
        pump(50);
    CloseHandle(thread);

    /* a minimized owner: its owned windows are not visible and are in no list; their parent is still the owner */
    ShowWindow(a, SW_MINIMIZE);
    pump(300);
    want[0] = c1;
    check_children("minimized owner", ea, want, 1);
    check_parent("dialog of a minimized owner", d, a);
    n = desktop_filtered(known, 6, want);
    ok(index_of(want, n, d) < 0 && index_of(want, n, t) < 0, "the desktop lists an owned window of a minimized owner\n");
    ShowWindow(a, SW_RESTORE);

done:
    if (ea) IUIAutomationElement_Release(ea);
    if (eh) IUIAutomationElement_Release(eh);
    DestroyWindow(o2);
    DestroyWindow(h);
    DestroyWindow(t);
    DestroyWindow(d);
    DestroyWindow(a);
    IUIAutomation_Release(ui);
    CoUninitialize();
}
