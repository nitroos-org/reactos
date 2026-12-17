/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LocalizedControlType of a top-level window and of a child window of a custom class
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045), the managed UI Automation client, en-US: the
 * element of a top-level window has ControlType Window and LocalizedControlType "window"; an element of
 * ControlType Pane has LocalizedControlType "pane". The names of the other control types are not tested.
 */

#include <apitest.h>
#include <ole2.h>
#include <oleauto.h>
#include <uiautomation.h>

static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM a, LPARAM b)
{
    return DefWindowProcW(w, m, a, b);
}

static int get_int(HUIANODE n, PROPERTYID id)
{
    VARIANT v;

    VariantInit(&v);
    if (FAILED(UiaGetPropertyValue(n, id, &v)) || V_VT(&v) != VT_I4)
        return -1;
    return V_I4(&v);
}

static void check_localized(HUIANODE n, const char *name, int control_type, const WCHAR *expected)
{
    VARIANT v;
    HRESULT hr;

    ok(get_int(n, UIA_ControlTypePropertyId) == control_type, "%s: control type %d, expected %d\n", name,
            get_int(n, UIA_ControlTypePropertyId), control_type);

    VariantInit(&v);
    hr = UiaGetPropertyValue(n, UIA_LocalizedControlTypePropertyId, &v);
    ok(hr == S_OK, "%s: UiaGetPropertyValue returned %#lx\n", name, hr);
    ok(V_VT(&v) == VT_BSTR, "%s: LocalizedControlType has type %d\n", name, V_VT(&v));
    if (V_VT(&v) == VT_BSTR)
        ok(V_BSTR(&v) && !lstrcmpW(V_BSTR(&v), expected), "%s: LocalizedControlType is %ls, expected %ls\n", name,
                V_BSTR(&v) ? V_BSTR(&v) : L"(null)", expected);
    VariantClear(&v);
}

static void check_cached(HUIANODE n, const char *name, const WCHAR *expected)
{
    PROPERTYID props[] = { UIA_LocalizedControlTypePropertyId };
    struct UiaCondition true_cond = { ConditionType_True };
    struct UiaCacheRequest req = { &true_cond, TreeScope_Element, props, 1, NULL, 0, AutomationElementMode_Full };
    SAFEARRAY *sa = NULL;
    BSTR tree = NULL;
    LONG idx[2] = { 0, 1 };
    VARIANT v;
    HRESULT hr;

    hr = UiaGetUpdatedCache(n, &req, NormalizeState_None, NULL, &sa, &tree);
    ok(hr == S_OK, "%s: UiaGetUpdatedCache returned %#lx\n", name, hr);
    if (hr == S_OK && sa)
    {
        VariantInit(&v);
        hr = SafeArrayGetElement(sa, idx, &v);
        ok(hr == S_OK && V_VT(&v) == VT_BSTR && V_BSTR(&v) && !lstrcmpW(V_BSTR(&v), expected),
                "%s: cached LocalizedControlType hr %#lx type %d\n", name, hr, V_VT(&v));
        VariantClear(&v);
        SafeArrayDestroy(sa);
    }
    SysFreeString(tree);
}

START_TEST(UiaLocalizedControlType)
{
    HINSTANCE h = GetModuleHandleW(NULL);
    WNDCLASSW wc = { 0 };
    HWND top, pane;
    HUIANODE n;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = h;
    wc.lpszClassName = L"UiaLocalizedControlType";
    RegisterClassW(&wc);
    top = CreateWindowW(wc.lpszClassName, L"UiaLocalizedControlType", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 400, 300, NULL, NULL, h, NULL);
    pane = CreateWindowW(wc.lpszClassName, L"P1", WS_CHILD | WS_VISIBLE, 5, 5, 80, 25, top, NULL, h, NULL);
    ok(top && pane, "the test windows were not created\n");
    if (!top || !pane)
        goto done;

    n = NULL;
    hr = UiaNodeFromHandle(top, &n);
    ok(hr == S_OK, "UiaNodeFromHandle(top) returned %#lx\n", hr);
    if (n)
    {
        check_localized(n, "top-level window", UIA_WindowControlTypeId, L"window");
        check_cached(n, "top-level window", L"window");
        UiaNodeRelease(n);
    }

    n = NULL;
    hr = UiaNodeFromHandle(pane, &n);
    ok(hr == S_OK, "UiaNodeFromHandle(child) returned %#lx\n", hr);
    if (n)
    {
        check_localized(n, "child window", UIA_PaneControlTypeId, L"pane");
        check_cached(n, "child window", L"pane");
        UiaNodeRelease(n);
    }

done:
    if (top)
        DestroyWindow(top);
    UnregisterClassW(wc.lpszClassName, h);
    CoUninitialize();
}
