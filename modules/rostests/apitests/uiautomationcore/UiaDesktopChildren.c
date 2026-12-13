/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the children of window elements and of the desktop in UI Automation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * A native client that walks the desktop saw no children at all: navigation from an HWND element to its child
 * windows was not implemented. Children are the visible child windows in z-order. Keeping invisible windows in the
 * raw view and the placement of owned windows are VERIFY ON ORACLE.
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>
#include <oleacc.h>
#include <initguid.h>
#include <uiautomation.h>

/* Children of a window element: its visible child windows in z-order. */
static void test_window_children(void)
{
    HWND parent, kid[4], cur;
    IUIAutomation *ui = NULL;
    IUIAutomationElement *pe = NULL;
    IUIAutomationTreeWalker *w = NULL;
    IUIAutomationElement *e = NULL, *nx;
    HWND got[8], wanted[8];
    int n = 0, want = 0, i;
    HRESULT hr;

    parent = CreateWindowA("STATIC", "parent", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 300, 300, NULL, NULL, NULL, NULL);
    ok(!!parent, "parent window\n");
    for (i = 0; i < 4; i++)
    {
        kid[i] = CreateWindowA("STATIC", "kid", WS_CHILD | (i == 2 ? 0 : WS_VISIBLE), 0, i * 20, 100, 20, parent,
                NULL, NULL, NULL);
        ok(!!kid[i], "child %d\n", i);
    }

    hr = CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&ui);
    ok(hr == S_OK, "CoCreateInstance %#lx\n", hr);
    if (FAILED(hr)) { DestroyWindow(parent); return; }
    hr = IUIAutomation_ElementFromHandle(ui, parent, &pe);
    ok(hr == S_OK && pe, "ElementFromHandle %#lx\n", hr);
    if (FAILED(hr) || !pe) { IUIAutomation_Release(ui); DestroyWindow(parent); return; }

    for (cur = GetWindow(parent, GW_CHILD); cur; cur = GetWindow(cur, GW_HWNDNEXT))
        if (IsWindowVisible(cur))
            wanted[want++] = cur;
    ok(want == 3, "visible children %d\n", want);

    IUIAutomation_get_RawViewWalker(ui, &w);
    hr = IUIAutomationTreeWalker_GetFirstChildElement(w, pe, &e);
    ok(hr == S_OK, "GetFirstChildElement %#lx\n", hr);
    while (e && n < 8)
    {
        UIA_HWND h = NULL;

        IUIAutomationElement_get_CurrentNativeWindowHandle(e, &h);
        got[n++] = (HWND)h;
        nx = NULL;
        IUIAutomationTreeWalker_GetNextSiblingElement(w, e, &nx);
        IUIAutomationElement_Release(e);
        e = nx;
    }
    ok(n == want, "walked %d children, expected %d\n", n, want);
    for (i = 0; i < n && i < want; i++)
        ok(got[i] == wanted[i], "child %d: %p, expected %p\n", i, got[i], wanted[i]);

    hr = IUIAutomationTreeWalker_GetLastChildElement(w, pe, &e);
    ok(hr == S_OK && e, "GetLastChildElement %#lx %p\n", hr, e);
    if (e && want == 3)
    {
        UIA_HWND h = NULL;

        IUIAutomationElement_get_CurrentNativeWindowHandle(e, &h);
        ok((HWND)h == wanted[want - 1], "last child %p, expected %p\n", h, wanted[want - 1]);
        nx = NULL;
        hr = IUIAutomationTreeWalker_GetPreviousSiblingElement(w, e, &nx);
        ok(hr == S_OK && nx, "GetPreviousSiblingElement %#lx\n", hr);
        if (nx)
        {
            IUIAutomationElement_get_CurrentNativeWindowHandle(nx, &h);
            ok((HWND)h == wanted[want - 2], "previous sibling %p, expected %p\n", h, wanted[want - 2]);
            IUIAutomationElement_Release(nx);
        }
    }
    if (e)
        IUIAutomationElement_Release(e);

    if (want)
    {
        hr = IUIAutomation_ElementFromHandle(ui, wanted[0], &e);
        ok(hr == S_OK && e, "ElementFromHandle child %#lx\n", hr);
        if (e)
        {
            nx = (IUIAutomationElement *)(ULONG_PTR)1;
            hr = IUIAutomationTreeWalker_GetFirstChildElement(w, e, &nx);
            ok(hr == S_OK && !nx, "child of a childless window: %#lx %p\n", hr, nx);
            IUIAutomationElement_Release(e);
        }
    }

    IUIAutomationTreeWalker_Release(w);
    IUIAutomationElement_Release(pe);
    IUIAutomation_Release(ui);
    DestroyWindow(parent);
}

static int count_walk(IUIAutomationTreeWalker *w, IUIAutomationElement *root, HWND find, BOOL *found)
{
    IUIAutomationElement *e = NULL, *nx;
    int n = 0;

    *found = FALSE;
    IUIAutomationTreeWalker_GetFirstChildElement(w, root, &e);
    while (e && n < 1000)
    {
        UIA_HWND h = NULL;

        n++;
        if (SUCCEEDED(IUIAutomationElement_get_CurrentNativeWindowHandle(e, &h)) && (HWND)h == find)
            *found = TRUE;
        nx = NULL;
        IUIAutomationTreeWalker_GetNextSiblingElement(w, e, &nx);
        IUIAutomationElement_Release(e);
        e = nx;
    }
    return n;
}

static void test_desktop_children(void)
{
    IUIAutomation *ui = NULL;
    IUIAutomationElement *root = NULL;
    IUIAutomationTreeWalker *w = NULL;
    IUIAutomationCondition *cond = NULL;
    IUIAutomationElementArray *arr = NULL;
    HWND hwnd;
    BOOL found;
    int n;
    int len = -1;
    HRESULT hr;

    hwnd = CreateWindowA("STATIC", "UiaDesktopChildren", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 0, 0, 200, 200,
            NULL, NULL, NULL, NULL);
    ok(!!hwnd, "window\n");

    hr = CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&ui);
    ok(hr == S_OK, "CoCreateInstance %#lx\n", hr);
    if (FAILED(hr)) { DestroyWindow(hwnd); return; }
    hr = IUIAutomation_GetRootElement(ui, &root);
    ok(hr == S_OK && root, "GetRootElement %#lx\n", hr);
    if (FAILED(hr) || !root)
    {
        IUIAutomation_Release(ui);
        DestroyWindow(hwnd);
        return;
    }

    IUIAutomation_get_RawViewWalker(ui, &w);
    n = count_walk(w, root, hwnd, &found);
    ok(n >= 1, "raw walker found no desktop children\n");
    IUIAutomationTreeWalker_Release(w);

    IUIAutomation_CreateTrueCondition(ui, &cond);
    hr = IUIAutomationElement_FindAll(root, TreeScope_Children, cond, &arr);
    ok(hr == S_OK, "FindAll %#lx\n", hr);
    ok(!!arr, "FindAll(Children) on the desktop returned no array\n");
    if (arr)
    {
        IUIAutomationElementArray_get_Length(arr, &len);
        ok(len >= 1, "FindAll(Children) length %d\n", len);
        ok(len == n, "FindAll length %d differs from the walker count %d\n", len, n);
        IUIAutomationElementArray_Release(arr);
    }
    IUIAutomationCondition_Release(cond);
    IUIAutomationElement_Release(root);
    IUIAutomation_Release(ui);
    DestroyWindow(hwnd);
}

START_TEST(UiaDesktopChildren)
{
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    test_desktop_children();
    test_window_children();
    CoUninitialize();
}
