/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ControlType and LocalizedControlType of windows of the common control classes
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045), en-US, the COM UI Automation client, a child window of
 * each class in a top-level window: the class gives the ControlType and the LocalizedControlType listed
 * in classes[] below.
 */

#include <apitest.h>
#include <ole2.h>
#include <oleauto.h>
#include <uiautomation.h>

static const struct
{
    const WCHAR *class_name;
    int control_type;
    const WCHAR *localized;
} classes[] =
{
    { L"SysTabControl32",    UIA_TabControlTypeId,         L"tab" },
    { L"SysTreeView32",      UIA_TreeControlTypeId,        L"tree" },
    { L"SysListView32",      UIA_ListControlTypeId,        L"list" },
    { L"msctls_progress32",  UIA_ProgressBarControlTypeId, L"progress bar" },
    { L"msctls_trackbar32",  UIA_SliderControlTypeId,      L"slider" },
    { L"msctls_statusbar32", UIA_StatusBarControlTypeId,   L"status bar" },
    { L"ToolbarWindow32",    UIA_ToolBarControlTypeId,     L"tool bar" },
    { L"SysHeader32",        UIA_HeaderControlTypeId,      L"header" },
    { L"msctls_updown32",    UIA_SpinnerControlTypeId,     L"spinner" },
    { L"tooltips_class32",   UIA_ToolTipControlTypeId,     L"tool tip" },
};

static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM a, LPARAM b)
{
    return DefWindowProcW(w, m, a, b);
}

START_TEST(UiaRealControlTypes)
{
    typedef struct { DWORD dwSize; DWORD dwICC; } ICC;
    typedef BOOL (WINAPI *PINIT)(const ICC *);
    HINSTANCE h = GetModuleHandleW(NULL);
    HMODULE comctl = LoadLibraryW(L"comctl32.dll");
    PINIT init = comctl ? (PINIT)GetProcAddress(comctl, "InitCommonControlsEx") : NULL;
    WNDCLASSW wc = { 0 };
    ICC icc = { sizeof(icc), 0xFFFF };
    HWND top;
    unsigned int i;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (init)
        init(&icc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = h;
    wc.lpszClassName = L"UiaRealControlTypes";
    RegisterClassW(&wc);
    top = CreateWindowW(wc.lpszClassName, L"UiaRealControlTypes", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 40, 500, 400, NULL, NULL, h, NULL);
    ok(top != NULL, "the test window was not created\n");
    if (!top)
        goto done;

    for (i = 0; i < ARRAY_SIZE(classes); i++)
    {
        HWND child = CreateWindowW(classes[i].class_name, L"", WS_CHILD | WS_VISIBLE, 5, 5 + i * 30, 120, 25, top, NULL, h, NULL);
        HUIANODE n = NULL;
        VARIANT v;
        HRESULT hr;

        ok(child != NULL, "%ls: the window was not created\n", classes[i].class_name);
        if (!child)
            continue;

        hr = UiaNodeFromHandle(child, &n);
        ok(hr == S_OK, "%ls: UiaNodeFromHandle returned %#lx\n", classes[i].class_name, hr);
        if (n)
        {
            VariantInit(&v);
            hr = UiaGetPropertyValue(n, UIA_ControlTypePropertyId, &v);
            ok(hr == S_OK, "%ls: control type: %#lx\n", classes[i].class_name, hr);
            ok(V_VT(&v) == VT_I4 && V_I4(&v) == classes[i].control_type, "%ls: ControlType is %d (type %d), expected %d\n",
                    classes[i].class_name, V_VT(&v) == VT_I4 ? V_I4(&v) : -1, V_VT(&v), classes[i].control_type);
            VariantClear(&v);

            VariantInit(&v);
            hr = UiaGetPropertyValue(n, UIA_LocalizedControlTypePropertyId, &v);
            ok(hr == S_OK, "%ls: localized control type: %#lx\n", classes[i].class_name, hr);
            ok(V_VT(&v) == VT_BSTR && V_BSTR(&v) && !lstrcmpW(V_BSTR(&v), classes[i].localized),
                    "%ls: LocalizedControlType is %ls (type %d), expected %ls\n", classes[i].class_name,
                    V_VT(&v) == VT_BSTR && V_BSTR(&v) ? V_BSTR(&v) : L"(none)", V_VT(&v), classes[i].localized);
            VariantClear(&v);
            UiaNodeRelease(n);
        }
        DestroyWindow(child);
    }

done:
    if (top)
        DestroyWindow(top);
    UnregisterClassW(wc.lpszClassName, h);
    CoUninitialize();
}
