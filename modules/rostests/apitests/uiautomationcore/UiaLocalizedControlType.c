/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     LocalizedControlType of a top-level window and of a child window of a custom class
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 22H2 (build 19045), the managed UI Automation client, en-US: the
 * element of a top-level window has ControlType Window and LocalizedControlType "window"; an element of
 * ControlType Pane has LocalizedControlType "pane"; a provider of each of the control types 50000..50040 gets the
 * names listed in control_type_names.
 */

#include <apitest.h>
#include <ole2.h>
#include <oleauto.h>
#include <uiautomation.h>
#include <stdio.h>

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

static const struct
{
    int control_type;
    const WCHAR *name;
} control_type_names[] =
{
    { UIA_ButtonControlTypeId, L"button" },
    { UIA_CalendarControlTypeId, L"calendar" },
    { UIA_CheckBoxControlTypeId, L"check box" },
    { UIA_ComboBoxControlTypeId, L"combo box" },
    { UIA_EditControlTypeId, L"edit" },
    { UIA_HyperlinkControlTypeId, L"link" },
    { UIA_ImageControlTypeId, L"image" },
    { UIA_ListItemControlTypeId, L"list item" },
    { UIA_ListControlTypeId, L"list" },
    { UIA_MenuControlTypeId, L"menu" },
    { UIA_MenuBarControlTypeId, L"menu bar" },
    { UIA_MenuItemControlTypeId, L"menu item" },
    { UIA_ProgressBarControlTypeId, L"progress bar" },
    { UIA_RadioButtonControlTypeId, L"radio button" },
    { UIA_ScrollBarControlTypeId, L"scroll bar" },
    { UIA_SliderControlTypeId, L"slider" },
    { UIA_SpinnerControlTypeId, L"spinner" },
    { UIA_StatusBarControlTypeId, L"status bar" },
    { UIA_TabControlTypeId, L"tab" },
    { UIA_TabItemControlTypeId, L"tab item" },
    { UIA_TextControlTypeId, L"text" },
    { UIA_ToolBarControlTypeId, L"tool bar" },
    { UIA_ToolTipControlTypeId, L"tool tip" },
    { UIA_TreeControlTypeId, L"tree" },
    { UIA_TreeItemControlTypeId, L"tree item" },
    { UIA_CustomControlTypeId, L"custom" },
    { UIA_GroupControlTypeId, L"group" },
    { UIA_ThumbControlTypeId, L"thumb" },
    { UIA_DataGridControlTypeId, L"data grid" },
    { UIA_DataItemControlTypeId, L"item" },
    { UIA_DocumentControlTypeId, L"document" },
    { UIA_SplitButtonControlTypeId, L"split button" },
    { UIA_WindowControlTypeId, L"window" },
    { UIA_PaneControlTypeId, L"pane" },
    { UIA_HeaderControlTypeId, L"header" },
    { UIA_HeaderItemControlTypeId, L"header item" },
    { UIA_TableControlTypeId, L"table" },
    { UIA_TitleBarControlTypeId, L"title bar" },
    { UIA_SeparatorControlTypeId, L"separator" },
    { UIA_SemanticZoomControlTypeId, L"semantic zoom" },
    { UIA_AppBarControlTypeId, L"app bar" },
};

struct provider
{
    IRawElementProviderSimple IRawElementProviderSimple_iface;
    int control_type;
};

static HRESULT WINAPI provider_QueryInterface(IRawElementProviderSimple *iface, REFIID riid, void **ppv)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IRawElementProviderSimple))
    {
        *ppv = iface;
        return S_OK;
    }
    *ppv = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI provider_AddRef(IRawElementProviderSimple *iface)
{
    return 2;
}

static ULONG WINAPI provider_Release(IRawElementProviderSimple *iface)
{
    return 1;
}

static HRESULT WINAPI provider_get_ProviderOptions(IRawElementProviderSimple *iface, enum ProviderOptions *options)
{
    *options = ProviderOptions_ServerSideProvider;
    return S_OK;
}

static HRESULT WINAPI provider_GetPatternProvider(IRawElementProviderSimple *iface, PATTERNID id, IUnknown **provider)
{
    *provider = NULL;
    return S_OK;
}

static HRESULT WINAPI provider_GetPropertyValue(IRawElementProviderSimple *iface, PROPERTYID id, VARIANT *ret)
{
    struct provider *p = CONTAINING_RECORD(iface, struct provider, IRawElementProviderSimple_iface);

    VariantInit(ret);
    if (id == UIA_ControlTypePropertyId)
    {
        V_VT(ret) = VT_I4;
        V_I4(ret) = p->control_type;
    }
    return S_OK;
}

static HRESULT WINAPI provider_get_HostRawElementProvider(IRawElementProviderSimple *iface,
        IRawElementProviderSimple **host)
{
    *host = NULL;
    return S_OK;
}

static IRawElementProviderSimpleVtbl provider_vtbl =
{
    provider_QueryInterface,
    provider_AddRef,
    provider_Release,
    provider_get_ProviderOptions,
    provider_GetPatternProvider,
    provider_GetPropertyValue,
    provider_get_HostRawElementProvider,
};

static void test_control_type_names(void)
{
    unsigned int i;

    for (i = 0; i < ARRAYSIZE(control_type_names); i++)
    {
        struct provider p;
        HUIANODE n = NULL;
        char name[32];
        HRESULT hr;

        p.IRawElementProviderSimple_iface.lpVtbl = &provider_vtbl;
        p.control_type = control_type_names[i].control_type;
        sprintf(name, "control type %d", p.control_type);

        hr = UiaNodeFromProvider(&p.IRawElementProviderSimple_iface, &n);
        ok(hr == S_OK, "%s: UiaNodeFromProvider returned %#lx\n", name, hr);
        if (n)
        {
            check_localized(n, name, p.control_type, control_type_names[i].name);
            UiaNodeRelease(n);
        }
    }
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

    test_control_type_names();

done:
    if (top)
        DestroyWindow(top);
    UnregisterClassW(wc.lpszClassName, h);
    CoUninitialize();
}
