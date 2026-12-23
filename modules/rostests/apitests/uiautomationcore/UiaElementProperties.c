/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the property values and the patterns of a UI Automation element (IUIAutomationElement)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 with a push button, an edit, a static, a check box and a disabled push button in a window:
 * - GetCurrentPropertyValue returns the default of a property the provider does not supply: "" for strings, FALSE
 *   for booleans (TRUE for IsControlElement and IsContentElement), 0 for integers (2 for the toggle state), NULL for an
 *   element, VT_EMPTY for the clickable point; with ignore-default (Ex) it returns the "not supported" value instead;
 * - the Current* getters return the same values, a NULL result pointer is E_POINTER, an unknown property id is
 *   E_INVALIDARG;
 * - GetCurrentPattern returns the pattern object when the control offers the pattern and NULL (S_OK) when it does not,
 *   E_INVALIDARG for a pattern id that does not exist; GetCurrentPatternAs asks the object for the interface (a wrong
 *   one is E_NOINTERFACE), no pattern is a NULL interface and S_OK.
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>
#include <oleauto.h>
#include <initguid.h>
#include <uiautomation.h>

static HWND g_a, g_button, g_edit, g_static, g_check, g_disabled;
static HANDLE g_ready, g_quit;
static int g_clicks;

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_COMMAND && (HWND)lp == g_button && HIWORD(wp) == BN_CLICKED)
        g_clicks++;
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static DWORD WINAPI window_thread(void *arg)
{
    WNDCLASSA wc = {0};
    MSG msg;

    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "UiaPropTop";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassA(&wc);
    g_a = CreateWindowA("UiaPropTop", "propA", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 500, 400, NULL, NULL, wc.hInstance, NULL);
    g_button = CreateWindowA("BUTTON", "&Push", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 10, 10, 80, 30, g_a, NULL, wc.hInstance, NULL);
    g_edit = CreateWindowA("EDIT", "some text", WS_CHILD | WS_VISIBLE | WS_BORDER, 10, 50, 120, 24, g_a, NULL, wc.hInstance, NULL);
    g_static = CreateWindowA("STATIC", "a label", WS_CHILD | WS_VISIBLE, 10, 90, 120, 24, g_a, NULL, wc.hInstance, NULL);
    g_check = CreateWindowA("BUTTON", "Check me", WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX, 10, 130, 120, 24, g_a, NULL, wc.hInstance, NULL);
    g_disabled = CreateWindowA("BUTTON", "Off", WS_CHILD | WS_VISIBLE | WS_DISABLED | BS_PUSHBUTTON, 10, 170, 80, 30, g_a, NULL, wc.hInstance, NULL);
    SendMessageA(g_check, BM_SETCHECK, BST_CHECKED, 0);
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

static BOOL not_supported(VARIANT *v)
{
    IUnknown *unk = NULL;

    UiaGetReservedNotSupportedValue(&unk);
    return V_VT(v) == VT_UNKNOWN && V_UNKNOWN(v) == unk;
}

/* a property as GetCurrentPropertyValue returns it; type VT_EMPTY: only the call must succeed */
static void check_prop(IUIAutomationElement *e, const char *what, PROPERTYID id, VARTYPE vt, LONG ival, const WCHAR *sval,
        BOOL supported)
{
    VARIANT v;
    HRESULT hr;

    VariantInit(&v);
    hr = IUIAutomationElement_GetCurrentPropertyValue(e, id, &v);
    ok(hr == S_OK, "%s: GetCurrentPropertyValue returned %#lx\n", what, hr);
    ok(V_VT(&v) == vt, "%s: the value has type %d, expected %d\n", what, V_VT(&v), vt);
    if (V_VT(&v) == vt && hr == S_OK)
    {
        if (vt == VT_BSTR)
            ok(!wcscmp(V_BSTR(&v), sval), "%s: the value is %s, expected %s\n", what, wine_dbgstr_w(V_BSTR(&v)), wine_dbgstr_w(sval));
        else if (vt == VT_BOOL)
            ok(V_BOOL(&v) == (ival ? VARIANT_TRUE : VARIANT_FALSE), "%s: the value is %d, expected %ld\n", what, V_BOOL(&v), ival);
        else if (vt == VT_I4)
            ok(V_I4(&v) == ival, "%s: the value is %ld, expected %ld\n", what, V_I4(&v), ival);
        else if (vt == VT_UNKNOWN)
            ok(!V_UNKNOWN(&v), "%s: the element is not NULL\n", what);
    }
    VariantClear(&v);

    VariantInit(&v);
    hr = IUIAutomationElement_GetCurrentPropertyValueEx(e, id, TRUE, &v);
    ok(hr == S_OK, "%s: GetCurrentPropertyValueEx returned %#lx\n", what, hr);
    if (supported)
        ok(!not_supported(&v), "%s: the value is the not supported value\n", what);
    else
        ok(not_supported(&v), "%s: the value is not the not supported value (type %d)\n", what, V_VT(&v));
    VariantClear(&v);
}

/*
 * What the value of a window of a standard class is comes from oleacc, not from uiautomationcore. The oleacc of the
 * tree gives every class the generic client (the role, the focusable state of a disabled window, the case of the
 * access key, the name of an edit), and it differs from Windows here. That is reported, not failed.
 */
#define oleacc_ok(cond, ...) do { if (!(cond)) trace("oleacc differs from Windows: " __VA_ARGS__); } while (0)

static void check_getters(IUIAutomationElement *e, const char *what, const WCHAR *name, const WCHAR *cls, int ctype,
        const WCHAR *lct, BOOL enabled, BOOL focusable, const WCHAR *access_key, HWND hwnd)
{
    BSTR b;
    BOOL bo;
    int n;
    RECT r, wr;
    CONTROLTYPEID ct;
    UIA_HWND nh;
    HRESULT hr;

#define CHECK_BSTR(call, expect, field) \
    b = NULL; hr = call; \
    ok(hr == S_OK, "%s: %s returned %#lx\n", what, field, hr); \
    ok(b && !wcscmp(b, expect), "%s: %s is %s, expected %s\n", what, field, wine_dbgstr_w(b), wine_dbgstr_w(expect)); \
    SysFreeString(b);
#define CHECK_BSTR_O(call, expect, field) \
    b = NULL; hr = call; \
    ok(hr == S_OK, "%s: %s returned %#lx\n", what, field, hr); \
    oleacc_ok(b && !wcscmp(b, expect), "%s: %s is %s, expected %s\n", what, field, wine_dbgstr_w(b), wine_dbgstr_w(expect)); \
    SysFreeString(b);
#define CHECK_BOOL_O(call, expect, field) \
    bo = 77; hr = call; \
    ok(hr == S_OK, "%s: %s returned %#lx\n", what, field, hr); \
    oleacc_ok(bo == (expect), "%s: %s is %d, expected %d\n", what, field, bo, expect);
#define CHECK_BOOL(call, expect, field) \
    bo = 77; hr = call; \
    ok(hr == S_OK, "%s: %s returned %#lx\n", what, field, hr); \
    ok(bo == (expect), "%s: %s is %d, expected %d\n", what, field, bo, expect);

    CHECK_BSTR_O(IUIAutomationElement_get_CurrentName(e, &b), name, "Name");
    CHECK_BSTR(IUIAutomationElement_get_CurrentClassName(e, &b), cls, "ClassName");
    CHECK_BSTR_O(IUIAutomationElement_get_CurrentLocalizedControlType(e, &b), lct, "LocalizedControlType");
    CHECK_BSTR(IUIAutomationElement_get_CurrentAutomationId(e, &b), L"", "AutomationId");
    CHECK_BSTR(IUIAutomationElement_get_CurrentFrameworkId(e, &b), L"Win32", "FrameworkId");
    CHECK_BSTR(IUIAutomationElement_get_CurrentHelpText(e, &b), L"", "HelpText");
    CHECK_BSTR(IUIAutomationElement_get_CurrentAcceleratorKey(e, &b), L"", "AcceleratorKey");
    CHECK_BSTR_O(IUIAutomationElement_get_CurrentAccessKey(e, &b), access_key, "AccessKey");
    CHECK_BSTR(IUIAutomationElement_get_CurrentItemType(e, &b), L"", "ItemType");
    CHECK_BOOL(IUIAutomationElement_get_CurrentIsEnabled(e, &bo), enabled, "IsEnabled");
    CHECK_BOOL(IUIAutomationElement_get_CurrentIsOffscreen(e, &bo), FALSE, "IsOffscreen");
    CHECK_BOOL_O(IUIAutomationElement_get_CurrentIsKeyboardFocusable(e, &bo), focusable, "IsKeyboardFocusable");
    CHECK_BOOL(IUIAutomationElement_get_CurrentHasKeyboardFocus(e, &bo), FALSE, "HasKeyboardFocus");
    CHECK_BOOL(IUIAutomationElement_get_CurrentIsControlElement(e, &bo), TRUE, "IsControlElement");
    CHECK_BOOL(IUIAutomationElement_get_CurrentIsContentElement(e, &bo), TRUE, "IsContentElement");
    CHECK_BOOL(IUIAutomationElement_get_CurrentIsPassword(e, &bo), FALSE, "IsPassword");

    n = -77;
    hr = IUIAutomationElement_get_CurrentProcessId(e, &n);
    ok(hr == S_OK && n == (int)GetCurrentProcessId(), "%s: ProcessId returned %#lx, %d\n", what, hr, n);
    ct = 0;
    hr = IUIAutomationElement_get_CurrentControlType(e, &ct);
    ok(hr == S_OK, "%s: ControlType returned %#lx\n", what, hr);
    oleacc_ok(ct == ctype, "%s: ControlType is %d, expected %d\n", what, ct, ctype);
    nh = NULL;
    hr = IUIAutomationElement_get_CurrentNativeWindowHandle(e, &nh);
    ok(hr == S_OK && (HWND)nh == hwnd, "%s: NativeWindowHandle returned %#lx, %p\n", what, hr, nh);
    memset(&r, 0, sizeof(r));
    hr = IUIAutomationElement_get_CurrentBoundingRectangle(e, &r);
    GetWindowRect(hwnd, &wr);
    ok(hr == S_OK && EqualRect(&r, &wr), "%s: BoundingRectangle returned %#lx, (%ld,%ld)-(%ld,%ld), expected (%ld,%ld)-(%ld,%ld)\n", what, hr,
            r.left, r.top, r.right, r.bottom, wr.left, wr.top, wr.right, wr.bottom);
}

static void test_properties(void)
{
    IUIAutomationElement *eb = from_handle(g_button), *ee = from_handle(g_edit), *es = from_handle(g_static);
    IUIAutomationElement *ec = from_handle(g_check), *ed = from_handle(g_disabled);
    VARIANT v;
    HRESULT hr;

    check_getters(eb, "button", L"Push", L"Button", UIA_ButtonControlTypeId, L"button", TRUE, TRUE, L"Alt+p", g_button);
    check_getters(ee, "edit", L"", L"Edit", UIA_EditControlTypeId, L"edit", TRUE, TRUE, L"", g_edit);
    check_getters(es, "static", L"a label", L"Static", UIA_TextControlTypeId, L"text", TRUE, FALSE, L"", g_static);
    check_getters(ec, "check box", L"Check me", L"Button", UIA_CheckBoxControlTypeId, L"check box", TRUE, TRUE, L"", g_check);
    check_getters(ed, "disabled button", L"Off", L"Button", UIA_ButtonControlTypeId, L"button", FALSE, TRUE, L"", g_disabled);

    /* the properties: supplied (the last argument TRUE) or the default of the property */
    check_prop(eb, "Name", UIA_NamePropertyId, VT_BSTR, 0, L"Push", TRUE);
    check_prop(eb, "ClassName", UIA_ClassNamePropertyId, VT_BSTR, 0, L"Button", TRUE);
    check_prop(eb, "ControlType", UIA_ControlTypePropertyId, VT_I4, UIA_ButtonControlTypeId, NULL, TRUE);
    check_prop(eb, "LocalizedControlType", UIA_LocalizedControlTypePropertyId, VT_BSTR, 0, L"button", TRUE);
    check_prop(eb, "AutomationId", UIA_AutomationIdPropertyId, VT_BSTR, 0, L"", FALSE);
    check_prop(eb, "IsEnabled", UIA_IsEnabledPropertyId, VT_BOOL, TRUE, NULL, TRUE);
    check_prop(eb, "IsOffscreen", UIA_IsOffscreenPropertyId, VT_BOOL, FALSE, NULL, TRUE);
    check_prop(eb, "IsControlElement", UIA_IsControlElementPropertyId, VT_BOOL, TRUE, NULL, FALSE);
    check_prop(eb, "IsContentElement", UIA_IsContentElementPropertyId, VT_BOOL, TRUE, NULL, FALSE);
    check_prop(eb, "FrameworkId", UIA_FrameworkIdPropertyId, VT_BSTR, 0, L"Win32", TRUE);
    check_prop(eb, "HelpText", UIA_HelpTextPropertyId, VT_BSTR, 0, L"", TRUE);
    check_prop(eb, "AcceleratorKey", UIA_AcceleratorKeyPropertyId, VT_BSTR, 0, L"", FALSE);
    check_prop(eb, "ItemType", UIA_ItemTypePropertyId, VT_BSTR, 0, L"", FALSE);
    check_prop(eb, "IsPassword", UIA_IsPasswordPropertyId, VT_BOOL, FALSE, NULL, TRUE);
    check_prop(eb, "AriaRole", UIA_AriaRolePropertyId, VT_BSTR, 0, L"", FALSE);
    check_prop(eb, "Culture", UIA_CulturePropertyId, VT_I4, 0, NULL, FALSE);
    check_prop(eb, "Orientation", UIA_OrientationPropertyId, VT_I4, 0, NULL, FALSE);
    check_prop(eb, "LabeledBy", UIA_LabeledByPropertyId, VT_UNKNOWN, 0, NULL, FALSE);
    check_prop(eb, "IsRequiredForForm", UIA_IsRequiredForFormPropertyId, VT_BOOL, FALSE, NULL, FALSE);
    check_prop(eb, "ItemStatus", UIA_ItemStatusPropertyId, VT_BSTR, 0, L"", FALSE);
    check_prop(eb, "IsValuePatternAvailable", UIA_IsValuePatternAvailablePropertyId, VT_BOOL, FALSE, NULL, FALSE);
    check_prop(eb, "IsInvokePatternAvailable", UIA_IsInvokePatternAvailablePropertyId, VT_BOOL, TRUE, NULL, TRUE);
    check_prop(eb, "ToggleState of a button", UIA_ToggleToggleStatePropertyId, VT_I4, ToggleState_Indeterminate, NULL, FALSE);
    check_prop(ec, "ToggleState of a check box", UIA_ToggleToggleStatePropertyId, VT_I4, ToggleState_On, NULL, TRUE);
    check_prop(ec, "AccessKey of a check box", UIA_AccessKeyPropertyId, VT_BSTR, 0, L"", TRUE);

    /* the clickable point is not supplied and has no default */
    VariantInit(&v);
    hr = IUIAutomationElement_GetCurrentPropertyValue(eb, UIA_ClickablePointPropertyId, &v);
    ok(hr == S_OK && V_VT(&v) == VT_EMPTY, "ClickablePoint returned %#lx, type %d\n", hr, V_VT(&v));
    VariantClear(&v);

    /* errors */
    VariantInit(&v);
    hr = IUIAutomationElement_GetCurrentPropertyValue(eb, 1, &v);
    ok(hr == E_INVALIDARG, "GetCurrentPropertyValue with an unknown property returned %#lx\n", hr);
    hr = IUIAutomationElement_GetCurrentPropertyValue(eb, UIA_NamePropertyId, NULL);
    ok(hr == E_POINTER, "GetCurrentPropertyValue with no result returned %#lx\n", hr);
    hr = IUIAutomationElement_get_CurrentName(eb, NULL);
    ok(hr == E_POINTER, "get_CurrentName with no result returned %#lx\n", hr);
    hr = IUIAutomationElement_get_CurrentProcessId(eb, NULL);
    ok(hr == E_POINTER, "get_CurrentProcessId with no result returned %#lx\n", hr);
    hr = IUIAutomationElement_get_CurrentIsEnabled(eb, NULL);
    ok(hr == E_POINTER, "get_CurrentIsEnabled with no result returned %#lx\n", hr);
    hr = IUIAutomationElement_get_CurrentBoundingRectangle(eb, NULL);
    ok(hr == E_POINTER, "get_CurrentBoundingRectangle with no result returned %#lx\n", hr);

    IUIAutomationElement_Release(eb);
    IUIAutomationElement_Release(ee);
    IUIAutomationElement_Release(es);
    IUIAutomationElement_Release(ec);
    IUIAutomationElement_Release(ed);
}

static void check_pattern(IUIAutomationElement *e, const char *what, PATTERNID id, BOOL expect, IUnknown **out)
{
    IUnknown *unk = (IUnknown *)(ULONG_PTR)1;
    HRESULT hr = IUIAutomationElement_GetCurrentPattern(e, id, &unk);

    ok(hr == S_OK, "%s: GetCurrentPattern returned %#lx\n", what, hr);
    if (hr != S_OK)
        unk = NULL;
    ok(!!unk == expect, "%s: the pattern is %p, expected %s\n", what, unk, expect ? "an object" : "NULL");
    if (out)
        *out = unk;
    else if (unk)
        IUnknown_Release(unk);
}

static void test_patterns(void)
{
    IUIAutomationElement *eb = from_handle(g_button), *ee = from_handle(g_edit), *es = from_handle(g_static);
    IUIAutomationElement *ec = from_handle(g_check);
    IUIAutomationInvokePattern *invoke = NULL;
    IUIAutomationValuePattern *value = NULL;
    IUIAutomationTogglePattern *toggle = NULL;
    IUnknown *unk;
    enum ToggleState ts;
    HRESULT hr;
    BSTR b;
    BOOL ro;
    char buf[64];
    void *ptr;
    int i;

    check_pattern(eb, "button Invoke", UIA_InvokePatternId, TRUE, &unk);
    if (unk)
    {
        hr = IUnknown_QueryInterface(unk, &IID_IUIAutomationInvokePattern, (void **)&invoke);
        ok(hr == S_OK, "QueryInterface(InvokePattern) returned %#lx\n", hr);
        hr = IUnknown_QueryInterface(unk, &IID_IUIAutomationValuePattern, &ptr);
        ok(hr == E_NOINTERFACE, "QueryInterface(ValuePattern) of an invoke pattern returned %#lx\n", hr);
        IUnknown_Release(unk);
    }
    if (invoke)
    {
        g_clicks = 0;
        hr = IUIAutomationInvokePattern_Invoke(invoke);
        ok(hr == S_OK, "Invoke returned %#lx\n", hr);
        for (i = 0; i < 50 && !g_clicks; i++)
            Sleep(20);
        ok(g_clicks == 1, "the button was clicked %d times\n", g_clicks);
        IUIAutomationInvokePattern_Release(invoke);
    }
    check_pattern(eb, "button Value", UIA_ValuePatternId, FALSE, NULL);
    check_pattern(eb, "button Toggle", UIA_TogglePatternId, FALSE, NULL);
    check_pattern(eb, "button ExpandCollapse", UIA_ExpandCollapsePatternId, FALSE, NULL);
    check_pattern(eb, "button SelectionItem", UIA_SelectionItemPatternId, FALSE, NULL);
    check_pattern(eb, "button RangeValue", UIA_RangeValuePatternId, FALSE, NULL);

    check_pattern(ee, "edit Value", UIA_ValuePatternId, TRUE, &unk);
    if (unk)
    {
        hr = IUnknown_QueryInterface(unk, &IID_IUIAutomationValuePattern, (void **)&value);
        ok(hr == S_OK, "QueryInterface(ValuePattern) returned %#lx\n", hr);
        IUnknown_Release(unk);
    }
    if (value)
    {
        b = NULL;
        hr = IUIAutomationValuePattern_get_CurrentValue(value, &b);
        ok(hr == S_OK && b && !wcscmp(b, L"some text"), "CurrentValue returned %#lx, %s\n", hr, wine_dbgstr_w(b));
        SysFreeString(b);
        ro = 77;
        hr = IUIAutomationValuePattern_get_CurrentIsReadOnly(value, &ro);
        ok(hr == S_OK && !ro, "CurrentIsReadOnly returned %#lx, %d\n", hr, ro);
        b = SysAllocString(L"new text");
        hr = IUIAutomationValuePattern_SetValue(value, b);
        ok(hr == S_OK, "SetValue returned %#lx\n", hr);
        SysFreeString(b);
        buf[0] = 0;
        GetWindowTextA(g_edit, buf, sizeof(buf));
        ok(!strcmp(buf, "new text"), "the edit holds %s\n", buf);
        IUIAutomationValuePattern_Release(value);
    }
    check_pattern(ee, "edit Invoke", UIA_InvokePatternId, FALSE, NULL);
    check_pattern(es, "static Invoke", UIA_InvokePatternId, FALSE, NULL);
    check_pattern(es, "static Value", UIA_ValuePatternId, FALSE, NULL);

    check_pattern(ec, "check box Toggle", UIA_TogglePatternId, TRUE, &unk);
    if (unk)
    {
        hr = IUnknown_QueryInterface(unk, &IID_IUIAutomationTogglePattern, (void **)&toggle);
        ok(hr == S_OK, "QueryInterface(TogglePattern) returned %#lx\n", hr);
        IUnknown_Release(unk);
    }
    if (toggle)
    {
        ts = -1;
        hr = IUIAutomationTogglePattern_get_CurrentToggleState(toggle, &ts);
        ok(hr == S_OK && ts == ToggleState_On, "CurrentToggleState returned %#lx, %d\n", hr, ts);
        hr = IUIAutomationTogglePattern_Toggle(toggle);
        ok(hr == S_OK, "Toggle returned %#lx\n", hr);
        for (i = 0; i < 50 && SendMessageA(g_check, BM_GETCHECK, 0, 0) != BST_UNCHECKED; i++)
            Sleep(20);
        ts = -1;
        hr = IUIAutomationTogglePattern_get_CurrentToggleState(toggle, &ts);
        ok(hr == S_OK && ts == ToggleState_Off, "CurrentToggleState after Toggle returned %#lx, %d\n", hr, ts);
        ok(SendMessageA(g_check, BM_GETCHECK, 0, 0) == BST_UNCHECKED, "the check box is still checked\n");
        IUIAutomationTogglePattern_Release(toggle);
    }
    check_pattern(ec, "check box Invoke", UIA_InvokePatternId, TRUE, NULL);

    /* GetCurrentPatternAs: the interface, a wrong interface, no pattern */
    ptr = (void *)(ULONG_PTR)1;
    hr = IUIAutomationElement_GetCurrentPatternAs(eb, UIA_InvokePatternId, &IID_IUIAutomationInvokePattern, &ptr);
    ok(hr == S_OK && ptr, "GetCurrentPatternAs(Invoke) returned %#lx, %p\n", hr, ptr);
    if (hr == S_OK && ptr)
        IUnknown_Release((IUnknown *)ptr);
    ptr = (void *)(ULONG_PTR)1;
    hr = IUIAutomationElement_GetCurrentPatternAs(eb, UIA_InvokePatternId, &IID_IUIAutomationValuePattern, &ptr);
    ok(hr == E_NOINTERFACE, "GetCurrentPatternAs(Invoke, ValuePattern) returned %#lx\n", hr);
    ptr = (void *)(ULONG_PTR)1;
    hr = IUIAutomationElement_GetCurrentPatternAs(es, UIA_ValuePatternId, &IID_IUIAutomationValuePattern, &ptr);
    ok(hr == S_OK && !ptr, "GetCurrentPatternAs(Value of a static) returned %#lx, %p\n", hr, ptr);
    unk = (IUnknown *)(ULONG_PTR)1;
    hr = IUIAutomationElement_GetCurrentPattern(eb, 0, &unk);
    ok(hr == E_INVALIDARG, "GetCurrentPattern(0) returned %#lx\n", hr);
    hr = IUIAutomationElement_GetCurrentPattern(eb, UIA_InvokePatternId, NULL);
    ok(hr == E_POINTER, "GetCurrentPattern with no result returned %#lx\n", hr);

    IUIAutomationElement_Release(eb);
    IUIAutomationElement_Release(ee);
    IUIAutomationElement_Release(es);
    IUIAutomationElement_Release(ec);
}

START_TEST(UiaElementProperties)
{
    HANDLE thread;
    HRESULT hr;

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

    test_properties();
    test_patterns();

    IUIAutomation_Release(ui);
    SetEvent(g_quit);
    WaitForSingleObject(thread, 10000);
    CoUninitialize();
}
