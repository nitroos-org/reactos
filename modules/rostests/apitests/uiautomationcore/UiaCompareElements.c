/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the comparison of UI Automation elements and runtime ids, and for the content view
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (a window with a button, an edit, a static and a group box):
 * - the runtime id of the element of a window is {42, window handle}, the root element has {42, desktop handle};
 * - CompareElements is TRUE for the same window reached twice (ElementFromHandle, a walk from the root) and FALSE for
 *   two different windows; a NULL element or a NULL result pointer is E_POINTER;
 * - CompareRuntimeIds compares the integers (a different value or length is FALSE, two empty arrays are equal),
 *   a NULL array or result is E_POINTER, an array that does not hold integers is E_INVALIDARG;
 * - the content view condition is Not(Or(IsControlElement = FALSE, IsContentElement = FALSE)); the windows of the
 *   test return TRUE for both properties (GetCurrentPropertyValue, not implemented here) and all three walkers list the same children (Windows lists the title bar
 *   as a fifth element without a window handle after the four child windows; only the handles are compared).
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>
#include <oleauto.h>
#include <initguid.h>
#include <uiautomation.h>

static HWND g_a, g_b, g_e, g_s, g_g;
static HANDLE g_ready, g_quit;

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static DWORD WINAPI window_thread(void *arg)
{
    WNDCLASSA wc = {0};
    MSG msg;

    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "UiaCmpTop";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassA(&wc);
    g_a = CreateWindowA("UiaCmpTop", "cmpA", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 500, 400, NULL, NULL, wc.hInstance, NULL);
    g_b = CreateWindowA("BUTTON", "ok", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 10, 10, 80, 30, g_a, NULL, wc.hInstance, NULL);
    g_e = CreateWindowA("EDIT", "text", WS_CHILD | WS_VISIBLE | WS_BORDER, 10, 50, 120, 24, g_a, NULL, wc.hInstance, NULL);
    g_s = CreateWindowA("STATIC", "label", WS_CHILD | WS_VISIBLE, 10, 90, 120, 24, g_a, NULL, wc.hInstance, NULL);
    g_g = CreateWindowA("BUTTON", "group", WS_CHILD | WS_VISIBLE | BS_GROUPBOX, 150, 10, 100, 100, g_a, NULL, wc.hInstance, NULL);
    SetEvent(g_ready);
    while (MsgWaitForMultipleObjects(1, &g_quit, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0)
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    DestroyWindow(g_a);
    return 0;
}

static IUIAutomation *ui;

static IUIAutomationElement *from_handle(HWND hwnd)
{
    IUIAutomationElement *e = NULL;
    HRESULT hr = IUIAutomation_ElementFromHandle(ui, (UIA_HWND)hwnd, &e);

    ok(hr == S_OK && e, "ElementFromHandle(%p) returned %#lx\n", hwnd, hr);
    return e;
}

static BOOL compare(IUIAutomationElement *a, IUIAutomationElement *b, const char *what)
{
    BOOL m = 77;
    HRESULT hr = IUIAutomation_CompareElements(ui, a, b, &m);

    ok(hr == S_OK, "%s: CompareElements returned %#lx\n", what, hr);
    return hr == S_OK && m == TRUE;
}

static SAFEARRAY *ids(const int *v, int n)
{
    SAFEARRAY *sa = SafeArrayCreateVector(VT_I4, 0, n);
    LONG i;

    for (i = 0; i < n; i++)
        SafeArrayPutElement(sa, &i, (void *)&v[i]);
    return sa;
}

static void compare_ids(SAFEARRAY *a, SAFEARRAY *b, HRESULT want_hr, BOOL want, const char *what)
{
    BOOL m = 77;
    HRESULT hr = IUIAutomation_CompareRuntimeIds(ui, a, b, &m);

    ok(hr == want_hr, "%s: CompareRuntimeIds returned %#lx, expected %#lx\n", what, hr, want_hr);
    if (hr == S_OK)
        ok(m == want, "%s: match is %d, expected %d\n", what, m, want);
}

static void test_runtime_ids(IUIAutomationElement *ea, IUIAutomationElement *root)
{
    IUIAutomationElement *e;
    SAFEARRAY *sa = NULL;
    HRESULT hr;
    LONG lb, ub;
    int v0 = 0, v1 = 0, k;
    HWND hwnds[2] = { g_a, GetDesktopWindow() };

    for (k = 0; k < 2; k++)
    {
        e = k ? root : ea;
        sa = NULL;
        hr = IUIAutomationElement_GetRuntimeId(e, &sa);
        ok(hr == S_OK && sa, "GetRuntimeId returned %#lx\n", hr);
        if (hr != S_OK || !sa)
            continue;
        SafeArrayGetLBound(sa, 1, &lb);
        SafeArrayGetUBound(sa, 1, &ub);
        ok(ub - lb + 1 == 2, "the runtime id has %ld integers\n", ub - lb + 1);
        if (ub - lb + 1 == 2)
        {
            LONG i0 = lb, i1 = lb + 1;

            SafeArrayGetElement(sa, &i0, &v0);
            SafeArrayGetElement(sa, &i1, &v1);
            ok(v0 == 42, "%s runtime id starts with %d\n", k ? "root" : "window", v0);
            ok(v1 == (int)(ULONG_PTR)hwnds[k], "%s runtime id holds %#x, expected %p\n", k ? "root" : "window", v1, hwnds[k]);
        }
        SafeArrayDestroy(sa);
    }
}

static void test_compare_ids(void)
{
    int x[2] = { 42, 100 }, y[2] = { 42, 101 }, z[3] = { 42, 100, 1 };
    SAFEARRAY *sx = ids(x, 2), *sx2 = ids(x, 2), *sy = ids(y, 2), *sz = ids(z, 3), *se = ids(x, 0), *sb;
    BOOL m = 77;
    HRESULT hr;

    compare_ids(sx, sx2, S_OK, TRUE, "equal");
    compare_ids(sx, sy, S_OK, FALSE, "different value");
    compare_ids(sx, sz, S_OK, FALSE, "different length");
    compare_ids(sx, sx, S_OK, TRUE, "same array");
    compare_ids(se, se, S_OK, TRUE, "two empty arrays");
    compare_ids(NULL, sx, E_POINTER, FALSE, "first array NULL");
    compare_ids(sx, NULL, E_POINTER, FALSE, "second array NULL");
    compare_ids(NULL, NULL, E_POINTER, FALSE, "both arrays NULL");
    hr = IUIAutomation_CompareRuntimeIds(ui, sx, sx2, NULL);
    ok(hr == E_POINTER, "CompareRuntimeIds with no result pointer returned %#lx\n", hr);
    sb = SafeArrayCreateVector(VT_BSTR, 0, 1);
    hr = IUIAutomation_CompareRuntimeIds(ui, sb, sx, &m);
    ok(hr == E_INVALIDARG, "CompareRuntimeIds with a BSTR array returned %#lx\n", hr);
    SafeArrayDestroy(sb);
    SafeArrayDestroy(sx);
    SafeArrayDestroy(sx2);
    SafeArrayDestroy(sy);
    SafeArrayDestroy(sz);
    SafeArrayDestroy(se);
}

static IUIAutomationElement *find_in_root(IUIAutomationElement *root, HWND hwnd)
{
    IUIAutomationTreeWalker *w = NULL;
    IUIAutomationElement *c = NULL, *n;
    int guard = 0;

    IUIAutomation_get_RawViewWalker(ui, &w);
    IUIAutomationTreeWalker_GetFirstChildElement(w, root, &c);
    while (c && guard++ < 1000)
    {
        UIA_HWND h = NULL;

        IUIAutomationElement_get_CurrentNativeWindowHandle(c, &h);
        if ((HWND)h == hwnd)
            break;
        n = NULL;
        IUIAutomationTreeWalker_GetNextSiblingElement(w, c, &n);
        IUIAutomationElement_Release(c);
        c = n;
    }
    IUIAutomationTreeWalker_Release(w);
    return c;
}

static int children(IUIAutomationTreeWalker *w, IUIAutomationElement *e, HWND *out)
{
    IUIAutomationElement *c = NULL, *n;
    int k = 0;

    IUIAutomationTreeWalker_GetFirstChildElement(w, e, &c);
    while (c && k < 16)
    {
        UIA_HWND h = NULL;

        IUIAutomationElement_get_CurrentNativeWindowHandle(c, &h);
        if (h)
            out[k++] = (HWND)h;
        n = NULL;
        IUIAutomationTreeWalker_GetNextSiblingElement(w, c, &n);
        IUIAutomationElement_Release(c);
        c = n;
    }
    return k;
}

static void test_content_view(IUIAutomationElement *ea)
{
    IUIAutomationTreeWalker *raw = NULL, *content = NULL;
    IUIAutomationCondition *cond = NULL;
    IUIAutomationNotCondition *not_cond = NULL;
    HWND r[16], c[16];
    int nr, nc, i;
    HRESULT hr;

    hr = IUIAutomation_get_RawViewWalker(ui, &raw);
    ok(hr == S_OK, "get_RawViewWalker returned %#lx\n", hr);
    hr = IUIAutomation_get_ContentViewWalker(ui, &content);
    ok(hr == S_OK && content, "get_ContentViewWalker returned %#lx\n", hr);
    if (raw && content)
    {
        nr = children(raw, ea, r);
        nc = children(content, ea, c);
        ok(nr == 4 && nc == nr, "raw walker lists %d children, content walker %d, expected 4\n", nr, nc);
        for (i = 0; i < nr && i < nc; i++)
            ok(r[i] == c[i], "child %d: raw %p, content %p\n", i, r[i], c[i]);
    }
    if (raw)
        IUIAutomationTreeWalker_Release(raw);
    if (content)
        IUIAutomationTreeWalker_Release(content);

    hr = IUIAutomation_get_ContentViewCondition(ui, &cond);
    ok(hr == S_OK && cond, "get_ContentViewCondition returned %#lx\n", hr);
    if (cond)
    {
        hr = IUIAutomationCondition_QueryInterface(cond, &IID_IUIAutomationNotCondition, (void **)&not_cond);
        ok(hr == S_OK, "the content view condition is not a Not condition: %#lx\n", hr);
        if (not_cond)
        {
            IUIAutomationCondition *child = NULL;
            IUIAutomationOrCondition *or_cond = NULL;

            IUIAutomationNotCondition_GetChild(not_cond, &child);
            if (child)
            {
                int count = 0;

                hr = IUIAutomationCondition_QueryInterface(child, &IID_IUIAutomationOrCondition, (void **)&or_cond);
                ok(hr == S_OK, "the child of the content view condition is not an Or condition: %#lx\n", hr);
                if (or_cond)
                {
                    IUIAutomationOrCondition_get_ChildCount(or_cond, &count);
                    ok(count == 2, "the Or condition has %d children\n", count);
                    IUIAutomationOrCondition_Release(or_cond);
                }
                IUIAutomationCondition_Release(child);
            }
            IUIAutomationNotCondition_Release(not_cond);
        }
        IUIAutomationCondition_Release(cond);
    }
}

START_TEST(UiaCompareElements)
{
    IUIAutomationElement *ea, *ea2, *eb, *ee, *root, *walked;
    HANDLE thread;
    HRESULT hr;
    BOOL m = 77;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&ui);
    if (FAILED(hr))
    {
        skip("IUIAutomation not available: %#lx\n", hr);
        return;
    }

    g_ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_quit = CreateEventA(NULL, TRUE, FALSE, NULL);
    thread = CreateThread(NULL, 0, window_thread, NULL, 0, NULL);
    ok(WaitForSingleObject(g_ready, 10000) == WAIT_OBJECT_0, "the windows were not created\n");

    ea = from_handle(g_a);
    ea2 = from_handle(g_a);
    eb = from_handle(g_b);
    ee = from_handle(g_e);
    hr = IUIAutomation_GetRootElement(ui, &root);
    ok(hr == S_OK && root, "GetRootElement returned %#lx\n", hr);
    walked = find_in_root(root, g_a);
    ok(walked != NULL, "a walk from the root did not find the window\n");

    ok(compare(ea, ea2, "window twice"), "the same window reached by ElementFromHandle twice does not compare equal\n");
    ok(compare(ea, ea, "same pointer"), "an element does not compare equal to itself\n");
    ok(walked && compare(ea, walked, "FromHandle and walk"), "the window by ElementFromHandle and by a walk from the root do not compare equal\n");
    ok(!compare(ea, eb, "window and button"), "the window compares equal to its button\n");
    ok(!compare(eb, ee, "button and edit"), "the button compares equal to the edit\n");
    ok(!compare(ea, root, "window and root"), "the window compares equal to the root\n");
    ok(!walked || !compare(eb, walked, "button and walked window"), "the button compares equal to the window reached by a walk\n");
    hr = IUIAutomation_CompareElements(ui, NULL, ea, &m);
    ok(hr == E_POINTER, "CompareElements with a NULL element returned %#lx\n", hr);
    hr = IUIAutomation_CompareElements(ui, ea, ea, NULL);
    ok(hr == E_POINTER, "CompareElements with no result pointer returned %#lx\n", hr);

    test_runtime_ids(ea, root);
    test_compare_ids();
    test_content_view(ea);

    if (walked)
        IUIAutomationElement_Release(walked);
    if (root)
        IUIAutomationElement_Release(root);
    IUIAutomationElement_Release(ee);
    IUIAutomationElement_Release(eb);
    IUIAutomationElement_Release(ea2);
    IUIAutomationElement_Release(ea);
    IUIAutomation_Release(ui);
    SetEvent(g_quit);
    WaitForSingleObject(thread, 10000);
    CoUninitialize();
}
