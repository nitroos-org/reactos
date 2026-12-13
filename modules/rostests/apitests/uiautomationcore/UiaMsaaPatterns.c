/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the pattern providers of the MSAA proxy (UiaProviderFromIAccessible)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The role to pattern table is the one the proxy gives for the standard roles. On Windows 10 the exact table
 * (and the error codes of a disabled element) is VERIFY ON ORACLE; the rows here pin the behaviour of our proxy.
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>
#include <oleacc.h>
#include <initguid.h>
#include <uiautomation.h>

/* the pattern object functions are looked up: they are not exported before the change that adds them */
typedef HRESULT (WINAPI *PFN_UiaGetPatternProvider)(HUIANODE, PATTERNID, HUIAPATTERNOBJECT *);
typedef BOOL (WINAPI *PFN_UiaPatternRelease)(HUIAPATTERNOBJECT);
typedef HRESULT (WINAPI *PFN_PatternCall)(HUIAPATTERNOBJECT);
typedef HRESULT (WINAPI *PFN_ValueSetValue)(HUIAPATTERNOBJECT, LPCWSTR);
static PFN_UiaGetPatternProvider pUiaGetPatternProvider;
static PFN_UiaPatternRelease pUiaPatternRelease;
static PFN_PatternCall pInvokePattern_Invoke, pTogglePattern_Toggle, pExpandCollapsePattern_Expand, pExpandCollapsePattern_Collapse,
        pSelectionItemPattern_Select, pSelectionItemPattern_AddToSelection, pSelectionItemPattern_RemoveFromSelection;
static PFN_ValueSetValue pValuePattern_SetValue;

static BOOL load_pattern_exports(void)
{
    HMODULE m = GetModuleHandleW(L"uiautomationcore.dll");

    pUiaGetPatternProvider = (void *)GetProcAddress(m, "UiaGetPatternProvider");
    pUiaPatternRelease = (void *)GetProcAddress(m, "UiaPatternRelease");
    pInvokePattern_Invoke = (void *)GetProcAddress(m, "InvokePattern_Invoke");
    pTogglePattern_Toggle = (void *)GetProcAddress(m, "TogglePattern_Toggle");
    pValuePattern_SetValue = (void *)GetProcAddress(m, "ValuePattern_SetValue");
    pExpandCollapsePattern_Expand = (void *)GetProcAddress(m, "ExpandCollapsePattern_Expand");
    pExpandCollapsePattern_Collapse = (void *)GetProcAddress(m, "ExpandCollapsePattern_Collapse");
    pSelectionItemPattern_Select = (void *)GetProcAddress(m, "SelectionItemPattern_Select");
    pSelectionItemPattern_AddToSelection = (void *)GetProcAddress(m, "SelectionItemPattern_AddToSelection");
    pSelectionItemPattern_RemoveFromSelection = (void *)GetProcAddress(m, "SelectionItemPattern_RemoveFromSelection");
    return pUiaGetPatternProvider && pUiaPatternRelease && pInvokePattern_Invoke && pTogglePattern_Toggle && pValuePattern_SetValue &&
           pExpandCollapsePattern_Expand && pExpandCollapsePattern_Collapse && pSelectionItemPattern_Select &&
           pSelectionItemPattern_AddToSelection && pSelectionItemPattern_RemoveFromSelection;
}


struct acc
{
    IAccessible iface;
    IOleWindow olewin;
    LONG ref;
    HWND hwnd;
    LONG role;
    LONG state;
    WCHAR value[64];
    int do_default;
    int select_calls;
    LONG select_flags;
    int put_value;
};

static struct acc *impl(IAccessible *i) { return CONTAINING_RECORD(i, struct acc, iface); }
static struct acc *impl_ow(IOleWindow *i) { return CONTAINING_RECORD(i, struct acc, olewin); }

static HRESULT WINAPI a_QI(IAccessible *i, REFIID riid, void **ppv)
{
    struct acc *a = impl(i);
    *ppv = NULL;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDispatch) || IsEqualIID(riid, &IID_IAccessible))
        *ppv = &a->iface;
    else if (IsEqualIID(riid, &IID_IOleWindow))
        *ppv = &a->olewin;
    else
        return E_NOINTERFACE;
    InterlockedIncrement(&a->ref);
    return S_OK;
}
static ULONG WINAPI a_AddRef(IAccessible *i) { return InterlockedIncrement(&impl(i)->ref); }
static ULONG WINAPI a_Release(IAccessible *i) { return InterlockedDecrement(&impl(i)->ref); }
static HRESULT WINAPI a_GetTypeInfoCount(IAccessible *i, UINT *c) { return E_NOTIMPL; }
static HRESULT WINAPI a_GetTypeInfo(IAccessible *i, UINT n, LCID l, ITypeInfo **t) { return E_NOTIMPL; }
static HRESULT WINAPI a_GetIDsOfNames(IAccessible *i, REFIID r, LPOLESTR *n, UINT c, LCID l, DISPID *d) { return E_NOTIMPL; }
static HRESULT WINAPI a_Invoke(IAccessible *i, DISPID d, REFIID r, LCID l, WORD f, DISPPARAMS *p, VARIANT *v, EXCEPINFO *e, UINT *u) { return E_NOTIMPL; }
static HRESULT WINAPI a_get_accParent(IAccessible *i, IDispatch **p) { *p = NULL; return S_FALSE; }
static HRESULT WINAPI a_get_accChildCount(IAccessible *i, LONG *c) { *c = 0; return S_OK; }
static HRESULT WINAPI a_get_accChild(IAccessible *i, VARIANT v, IDispatch **p) { *p = NULL; return E_INVALIDARG; }
static HRESULT WINAPI a_get_accName(IAccessible *i, VARIANT v, BSTR *s) { *s = SysAllocString(L"x"); return S_OK; }
static HRESULT WINAPI a_get_accValue(IAccessible *i, VARIANT v, BSTR *s)
{
    struct acc *a = impl(i);
    *s = a->value[0] ? SysAllocString(a->value) : NULL;
    return a->value[0] ? S_OK : S_FALSE;
}
static HRESULT WINAPI a_get_accDescription(IAccessible *i, VARIANT v, BSTR *s) { *s = NULL; return S_FALSE; }
static HRESULT WINAPI a_get_accRole(IAccessible *i, VARIANT v, VARIANT *r)
{
    V_VT(r) = VT_I4; V_I4(r) = impl(i)->role; return S_OK;
}
static HRESULT WINAPI a_get_accState(IAccessible *i, VARIANT v, VARIANT *r)
{
    V_VT(r) = VT_I4; V_I4(r) = impl(i)->state; return S_OK;
}
static HRESULT WINAPI a_get_accHelp(IAccessible *i, VARIANT v, BSTR *s) { *s = NULL; return S_FALSE; }
static HRESULT WINAPI a_get_accHelpTopic(IAccessible *i, BSTR *f, VARIANT v, LONG *t) { return E_NOTIMPL; }
static HRESULT WINAPI a_get_accKeyboardShortcut(IAccessible *i, VARIANT v, BSTR *s) { *s = NULL; return S_FALSE; }
static HRESULT WINAPI a_get_accFocus(IAccessible *i, VARIANT *v) { VariantInit(v); return S_FALSE; }
static HRESULT WINAPI a_get_accSelection(IAccessible *i, VARIANT *v) { VariantInit(v); return S_FALSE; }
static HRESULT WINAPI a_get_accDefaultAction(IAccessible *i, VARIANT v, BSTR *s) { *s = SysAllocString(L"Press"); return S_OK; }
static HRESULT WINAPI a_accSelect(IAccessible *i, LONG f, VARIANT v)
{
    struct acc *a = impl(i); a->select_calls++; a->select_flags = f; return S_OK;
}
static HRESULT WINAPI a_accLocation(IAccessible *i, LONG *l, LONG *t, LONG *w, LONG *h, VARIANT v) { *l = *t = *w = *h = 0; return S_OK; }
static HRESULT WINAPI a_accNavigate(IAccessible *i, LONG d, VARIANT v, VARIANT *o) { VariantInit(o); return S_FALSE; }
static HRESULT WINAPI a_accHitTest(IAccessible *i, LONG x, LONG y, VARIANT *v) { VariantInit(v); return S_FALSE; }
static HRESULT WINAPI a_accDoDefaultAction(IAccessible *i, VARIANT v) { impl(i)->do_default++; return S_OK; }
static HRESULT WINAPI a_put_accName(IAccessible *i, VARIANT v, BSTR s) { return E_NOTIMPL; }
static HRESULT WINAPI a_put_accValue(IAccessible *i, VARIANT v, BSTR s)
{
    struct acc *a = impl(i);
    a->put_value++;
    lstrcpynW(a->value, s, ARRAY_SIZE(a->value));
    return S_OK;
}

static IAccessibleVtbl acc_vtbl = {
    a_QI, a_AddRef, a_Release, a_GetTypeInfoCount, a_GetTypeInfo, a_GetIDsOfNames, a_Invoke,
    a_get_accParent, a_get_accChildCount, a_get_accChild, a_get_accName, a_get_accValue, a_get_accDescription,
    a_get_accRole, a_get_accState, a_get_accHelp, a_get_accHelpTopic, a_get_accKeyboardShortcut, a_get_accFocus,
    a_get_accSelection, a_get_accDefaultAction, a_accSelect, a_accLocation, a_accNavigate, a_accHitTest,
    a_accDoDefaultAction, a_put_accName, a_put_accValue,
};

static HRESULT WINAPI ow_QI(IOleWindow *i, REFIID r, void **p) { return a_QI(&impl_ow(i)->iface, r, p); }
static ULONG WINAPI ow_AddRef(IOleWindow *i) { return a_AddRef(&impl_ow(i)->iface); }
static ULONG WINAPI ow_Release(IOleWindow *i) { return a_Release(&impl_ow(i)->iface); }
static HRESULT WINAPI ow_GetWindow(IOleWindow *i, HWND *h) { *h = impl_ow(i)->hwnd; return S_OK; }
static HRESULT WINAPI ow_Ctx(IOleWindow *i, BOOL b) { return E_NOTIMPL; }
static IOleWindowVtbl ow_vtbl = { ow_QI, ow_AddRef, ow_Release, ow_GetWindow, ow_Ctx };

static HWND g_hwnd;

static void acc_init(struct acc *a, LONG role, LONG state)
{
    memset(a, 0, sizeof(*a));
    a->iface.lpVtbl = &acc_vtbl;
    a->olewin.lpVtbl = &ow_vtbl;
    a->ref = 1;
    a->hwnd = g_hwnd;
    a->role = role;
    a->state = state;
}

static IRawElementProviderSimple *make_prov(struct acc *a)
{
    IRawElementProviderSimple *p = NULL;
    HRESULT hr = UiaProviderFromIAccessible(&a->iface, CHILDID_SELF, UIA_PFIA_DEFAULT, &p);

    ok(hr == S_OK, "UiaProviderFromIAccessible hr=%#lx\n", hr);
    return p;
}

static IUnknown *get_pat(IRawElementProviderSimple *p, PATTERNID id)
{
    IUnknown *u = (IUnknown *)(ULONG_PTR)0x1234;
    HRESULT hr = IRawElementProviderSimple_GetPatternProvider(p, id, &u);

    ok(hr == S_OK, "GetPatternProvider(%ld) hr=%#lx\n", (long)id, hr);
    return u;
}

static const PATTERNID ids[] = { UIA_InvokePatternId, UIA_ValuePatternId, UIA_TogglePatternId,
                                 UIA_ExpandCollapsePatternId, UIA_SelectionItemPatternId };
static const char *names[] = { "Invoke", "Value", "Toggle", "ExpandCollapse", "SelectionItem" };

/* mask bit i = ids[i] offered */
static void check_matrix(const char *what, LONG role, LONG state, unsigned mask)
{
    struct acc a;
    IRawElementProviderSimple *p;
    int i;

    acc_init(&a, role, state);
    p = make_prov(&a);
    if (!p) return;
    for (i = 0; i < 5; i++)
    {
        IUnknown *u = get_pat(p, ids[i]);
        ok(!!u == !!(mask & (1u << i)), "%s: %s pattern %s\n", what, names[i], u ? "offered" : "missing");
        if (u) IUnknown_Release(u);
    }
    IRawElementProviderSimple_Release(p);
}

static void test_matrix(void)
{
    check_matrix("button", ROLE_SYSTEM_PUSHBUTTON, STATE_SYSTEM_FOCUSABLE, 0x01);
    check_matrix("link", ROLE_SYSTEM_LINK, 0, 0x01);
    check_matrix("menuitem", ROLE_SYSTEM_MENUITEM, 0, 0x01);
    check_matrix("edit", ROLE_SYSTEM_TEXT, STATE_SYSTEM_FOCUSABLE, 0x02);
    check_matrix("combobox", ROLE_SYSTEM_COMBOBOX, 0, 0x02);
    check_matrix("checkbox", ROLE_SYSTEM_CHECKBUTTON, 0, 0x04);
    check_matrix("radio", ROLE_SYSTEM_RADIOBUTTON, 0, 0x10);
    check_matrix("listitem", ROLE_SYSTEM_LISTITEM, STATE_SYSTEM_SELECTABLE, 0x10);
    check_matrix("tab", ROLE_SYSTEM_PAGETAB, 0, 0x10);
    check_matrix("outline expanded", ROLE_SYSTEM_OUTLINEITEM, STATE_SYSTEM_EXPANDED, 0x08);
    check_matrix("splitbutton collapsed", ROLE_SYSTEM_BUTTONDROPDOWN, STATE_SYSTEM_COLLAPSED, 0x08);
    check_matrix("static", ROLE_SYSTEM_STATICTEXT, 0, 0);
    check_matrix("pane", ROLE_SYSTEM_PANE, 0, 0);
}

static void test_invoke(void)
{
    struct acc a;
    IRawElementProviderSimple *p;
    IInvokeProvider *inv = NULL;
    IUnknown *u;
    HRESULT hr;

    acc_init(&a, ROLE_SYSTEM_PUSHBUTTON, STATE_SYSTEM_FOCUSABLE);
    p = make_prov(&a);
    if (!p) return;
    u = get_pat(p, UIA_InvokePatternId);
    ok(!!u, "no Invoke\n");
    if (!u) { IRawElementProviderSimple_Release(p); return; }
    hr = IUnknown_QueryInterface(u, &IID_IInvokeProvider, (void **)&inv);
    ok(hr == S_OK, "QI IInvokeProvider %#lx\n", hr);
    hr = IInvokeProvider_Invoke(inv);
    ok(hr == S_OK, "Invoke %#lx\n", hr);
    ok(a.do_default == 1, "do_default %d\n", a.do_default);

    a.state |= STATE_SYSTEM_UNAVAILABLE;
    hr = IInvokeProvider_Invoke(inv);
    ok(hr == (HRESULT)UIA_E_ELEMENTNOTENABLED, "disabled Invoke %#lx\n", hr);
    ok(a.do_default == 1, "disabled did call the action: %d\n", a.do_default);

    IInvokeProvider_Release(inv);
    IUnknown_Release(u);
    IRawElementProviderSimple_Release(p);
    ok(a.ref == 1, "acc leaked: ref %ld\n", a.ref);
}

static void test_value(void)
{
    struct acc a;
    IRawElementProviderSimple *p;
    IValueProvider *v = NULL;
    IUnknown *u;
    BSTR s = NULL;
    BOOL ro = 5;
    HRESULT hr;

    acc_init(&a, ROLE_SYSTEM_TEXT, STATE_SYSTEM_FOCUSABLE);
    lstrcpyW(a.value, L"hello");
    p = make_prov(&a);
    if (!p) return;
    u = get_pat(p, UIA_ValuePatternId);
    ok(!!u, "no Value\n");
    if (!u) { IRawElementProviderSimple_Release(p); return; }
    hr = IUnknown_QueryInterface(u, &IID_IValueProvider, (void **)&v);
    ok(hr == S_OK, "QI %#lx\n", hr);
    hr = IValueProvider_get_Value(v, &s);
    ok(hr == S_OK && s && !lstrcmpW(s, L"hello"), "get_Value %#lx %s\n", hr, wine_dbgstr_w(s));
    SysFreeString(s);
    hr = IValueProvider_get_IsReadOnly(v, &ro);
    ok(hr == S_OK && ro == FALSE, "IsReadOnly %#lx %d\n", hr, ro);
    hr = IValueProvider_SetValue(v, L"world");
    ok(hr == S_OK && a.put_value == 1 && !lstrcmpW(a.value, L"world"), "SetValue %#lx %d\n", hr, a.put_value);

    a.state |= STATE_SYSTEM_READONLY;
    hr = IValueProvider_get_IsReadOnly(v, &ro);
    ok(hr == S_OK && ro == TRUE, "IsReadOnly(ro) %#lx %d\n", hr, ro);
    hr = IValueProvider_SetValue(v, L"again");
    ok(hr == (HRESULT)UIA_E_NOTSUPPORTED, "SetValue on read-only %#lx\n", hr);
    ok(a.put_value == 1, "read-only was written\n");

    a.value[0] = 0;
    hr = IValueProvider_get_Value(v, &s);
    ok(hr == S_OK && s && !s[0], "empty value %#lx %s\n", hr, wine_dbgstr_w(s));
    SysFreeString(s);

    IValueProvider_Release(v);
    IUnknown_Release(u);
    IRawElementProviderSimple_Release(p);
    ok(a.ref == 1, "acc leaked: ref %ld\n", a.ref);
}

static void test_toggle(void)
{
    struct acc a;
    IRawElementProviderSimple *p;
    IToggleProvider *t = NULL;
    IUnknown *u;
    enum ToggleState ts = 9;
    HRESULT hr;
    LONG st[3] = { 0, STATE_SYSTEM_CHECKED, STATE_SYSTEM_MIXED };
    enum ToggleState want[3] = { ToggleState_Off, ToggleState_On, ToggleState_Indeterminate };
    int i;

    acc_init(&a, ROLE_SYSTEM_CHECKBUTTON, 0);
    p = make_prov(&a);
    if (!p) return;
    u = get_pat(p, UIA_TogglePatternId);
    ok(!!u, "no Toggle\n");
    if (!u) { IRawElementProviderSimple_Release(p); return; }
    hr = IUnknown_QueryInterface(u, &IID_IToggleProvider, (void **)&t);
    ok(hr == S_OK, "QI %#lx\n", hr);
    for (i = 0; i < 3; i++)
    {
        a.state = st[i];
        hr = IToggleProvider_get_ToggleState(t, &ts);
        ok(hr == S_OK && ts == want[i], "state %d: hr %#lx ts %d\n", i, hr, ts);
    }
    a.state = STATE_SYSTEM_CHECKED | STATE_SYSTEM_MIXED;
    IToggleProvider_get_ToggleState(t, &ts);
    ok(ts == ToggleState_Indeterminate, "mixed wins: %d\n", ts);
    a.state = 0;
    hr = IToggleProvider_Toggle(t);
    ok(hr == S_OK && a.do_default == 1, "Toggle %#lx %d\n", hr, a.do_default);
    a.state = STATE_SYSTEM_UNAVAILABLE;
    hr = IToggleProvider_Toggle(t);
    ok(hr == (HRESULT)UIA_E_ELEMENTNOTENABLED && a.do_default == 1, "disabled Toggle %#lx %d\n", hr, a.do_default);

    IToggleProvider_Release(t);
    IUnknown_Release(u);
    IRawElementProviderSimple_Release(p);
    ok(a.ref == 1, "acc leaked: ref %ld\n", a.ref);
}

static void test_expcol(void)
{
    struct acc a;
    IRawElementProviderSimple *p;
    IExpandCollapseProvider *e = NULL;
    IUnknown *u;
    enum ExpandCollapseState es = 9;
    HRESULT hr;

    acc_init(&a, ROLE_SYSTEM_OUTLINEITEM, STATE_SYSTEM_COLLAPSED);
    p = make_prov(&a);
    if (!p) return;
    u = get_pat(p, UIA_ExpandCollapsePatternId);
    ok(!!u, "no ExpandCollapse\n");
    if (!u) { IRawElementProviderSimple_Release(p); return; }
    hr = IUnknown_QueryInterface(u, &IID_IExpandCollapseProvider, (void **)&e);
    ok(hr == S_OK, "QI %#lx\n", hr);
    hr = IExpandCollapseProvider_get_ExpandCollapseState(e, &es);
    ok(hr == S_OK && es == ExpandCollapseState_Collapsed, "state %#lx %d\n", hr, es);
    hr = IExpandCollapseProvider_Collapse(e);
    ok(hr == S_OK && a.do_default == 0, "Collapse when collapsed %#lx %d\n", hr, a.do_default);
    hr = IExpandCollapseProvider_Expand(e);
    ok(hr == S_OK && a.do_default == 1, "Expand %#lx %d\n", hr, a.do_default);
    a.state = STATE_SYSTEM_EXPANDED;
    hr = IExpandCollapseProvider_get_ExpandCollapseState(e, &es);
    ok(hr == S_OK && es == ExpandCollapseState_Expanded, "state %#lx %d\n", hr, es);
    hr = IExpandCollapseProvider_Expand(e);
    ok(hr == S_OK && a.do_default == 1, "Expand when expanded %#lx %d\n", hr, a.do_default);
    hr = IExpandCollapseProvider_Collapse(e);
    ok(hr == S_OK && a.do_default == 2, "Collapse %#lx %d\n", hr, a.do_default);
    a.state = STATE_SYSTEM_EXPANDED | STATE_SYSTEM_UNAVAILABLE;
    hr = IExpandCollapseProvider_Collapse(e);
    ok(hr == (HRESULT)UIA_E_ELEMENTNOTENABLED && a.do_default == 2, "disabled %#lx %d\n", hr, a.do_default);

    IExpandCollapseProvider_Release(e);
    IUnknown_Release(u);
    IRawElementProviderSimple_Release(p);
    ok(a.ref == 1, "acc leaked: ref %ld\n", a.ref);
}

static void test_selitem(void)
{
    struct acc a;
    IRawElementProviderSimple *p;
    ISelectionItemProvider *s = NULL;
    IRawElementProviderSimple *cont = (IRawElementProviderSimple *)(ULONG_PTR)1;
    IUnknown *u;
    BOOL sel = 5;
    HRESULT hr;

    acc_init(&a, ROLE_SYSTEM_LISTITEM, STATE_SYSTEM_SELECTABLE);
    p = make_prov(&a);
    if (!p) return;
    u = get_pat(p, UIA_SelectionItemPatternId);
    ok(!!u, "no SelectionItem\n");
    if (!u) { IRawElementProviderSimple_Release(p); return; }
    hr = IUnknown_QueryInterface(u, &IID_ISelectionItemProvider, (void **)&s);
    ok(hr == S_OK, "QI %#lx\n", hr);
    hr = ISelectionItemProvider_get_IsSelected(s, &sel);
    ok(hr == S_OK && sel == FALSE, "IsSelected %#lx %d\n", hr, sel);
    a.state |= STATE_SYSTEM_SELECTED;
    hr = ISelectionItemProvider_get_IsSelected(s, &sel);
    ok(hr == S_OK && sel == TRUE, "IsSelected %#lx %d\n", hr, sel);
    hr = ISelectionItemProvider_Select(s);
    ok(hr == S_OK && a.select_calls == 1 && a.select_flags == (SELFLAG_TAKEFOCUS | SELFLAG_TAKESELECTION),
       "Select %#lx %d %#lx\n", hr, a.select_calls, a.select_flags);
    hr = ISelectionItemProvider_AddToSelection(s);
    ok(hr == S_OK && a.select_flags == SELFLAG_ADDSELECTION, "Add %#lx %#lx\n", hr, a.select_flags);
    hr = ISelectionItemProvider_RemoveFromSelection(s);
    ok(hr == S_OK && a.select_flags == SELFLAG_REMOVESELECTION, "Remove %#lx %#lx\n", hr, a.select_flags);
    hr = ISelectionItemProvider_get_SelectionContainer(s, &cont);
    ok(hr == S_OK, "container %#lx\n", hr);
    if (cont) IRawElementProviderSimple_Release(cont);

    ISelectionItemProvider_Release(s);
    IUnknown_Release(u);
    IRawElementProviderSimple_Release(p);

    /* a radio button reports its checked state as selected */
    acc_init(&a, ROLE_SYSTEM_RADIOBUTTON, STATE_SYSTEM_CHECKED);
    p = make_prov(&a);
    if (!p) return;
    u = get_pat(p, UIA_SelectionItemPatternId);
    ok(!!u, "radio: no SelectionItem\n");
    if (u)
    {
        IUnknown_QueryInterface(u, &IID_ISelectionItemProvider, (void **)&s);
        sel = 5;
        hr = ISelectionItemProvider_get_IsSelected(s, &sel);
        ok(hr == S_OK && sel == TRUE, "radio IsSelected %#lx %d\n", hr, sel);
        ISelectionItemProvider_Release(s);
        IUnknown_Release(u);
    }
    IRawElementProviderSimple_Release(p);
}

/* The client sees the availability properties through the node. */
static void test_client_availability(void)
{
    struct acc a;
    IRawElementProviderSimple *p;
    HUIANODE node = NULL;
    HRESULT hr;
    VARIANT v;
    static const struct { LONG role, state; PROPERTYID prop; int want; } rows[] = {
        { ROLE_SYSTEM_PUSHBUTTON, 0, UIA_IsInvokePatternAvailablePropertyId, 1 },
        { ROLE_SYSTEM_PUSHBUTTON, 0, UIA_IsTogglePatternAvailablePropertyId, 0 },
        { ROLE_SYSTEM_CHECKBUTTON, 0, UIA_IsTogglePatternAvailablePropertyId, 1 },
        { ROLE_SYSTEM_TEXT, 0, UIA_IsValuePatternAvailablePropertyId, 1 },
        { ROLE_SYSTEM_OUTLINEITEM, STATE_SYSTEM_COLLAPSED, UIA_IsExpandCollapsePatternAvailablePropertyId, 1 },
        { ROLE_SYSTEM_LISTITEM, STATE_SYSTEM_SELECTABLE, UIA_IsSelectionItemPatternAvailablePropertyId, 1 },
        { ROLE_SYSTEM_STATICTEXT, 0, UIA_IsInvokePatternAvailablePropertyId, 0 },
    };
    int i;

    for (i = 0; i < ARRAY_SIZE(rows); i++)
    {
        acc_init(&a, rows[i].role, rows[i].state);
        p = make_prov(&a);
        if (!p) continue;
        hr = UiaNodeFromProvider(p, &node);
        ok(hr == S_OK, "row %d UiaNodeFromProvider %#lx\n", i, hr);
        if (SUCCEEDED(hr))
        {
            VariantInit(&v);
            hr = UiaGetPropertyValue(node, rows[i].prop, &v);
            ok(hr == S_OK && V_VT(&v) == VT_BOOL && !!V_BOOL(&v) == rows[i].want,
               "row %d: hr %#lx vt %d val %d want %d\n", i, hr, V_VT(&v), V_VT(&v) == VT_BOOL ? V_BOOL(&v) : -1, rows[i].want);
            VariantClear(&v);
            UiaNodeRelease(node);
        }
        IRawElementProviderSimple_Release(p);
    }
}

/* Pattern property values and the pattern object calls, through the node. */
static void test_client_patterns(void)
{
    if (!load_pattern_exports())
    {
        ok(0, "UiaGetPatternProvider and the pattern functions are not exported by uiautomationcore\n");
        return;
    }
    struct acc a;
    IRawElementProviderSimple *p;
    HUIANODE node = NULL;
    HUIAPATTERNOBJECT obj = NULL;
    HRESULT hr;
    VARIANT v;

    /* toggle */
    acc_init(&a, ROLE_SYSTEM_CHECKBUTTON, STATE_SYSTEM_CHECKED);
    p = make_prov(&a);
    if (!p) return;
    hr = UiaNodeFromProvider(p, &node);
    ok(hr == S_OK, "UiaNodeFromProvider %#lx\n", hr);
    if (FAILED(hr)) { IRawElementProviderSimple_Release(p); return; }
    VariantInit(&v);
    hr = UiaGetPropertyValue(node, UIA_ToggleToggleStatePropertyId, &v);
    ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == ToggleState_On, "ToggleState hr %#lx vt %d\n", hr, V_VT(&v));
    VariantClear(&v);
    hr = UiaGetPropertyValue(node, UIA_ExpandCollapseExpandCollapseStatePropertyId, &v);
    ok(hr == S_OK && V_VT(&v) == VT_UNKNOWN, "unsupported pattern property: hr %#lx vt %d\n", hr, V_VT(&v));
    VariantClear(&v);

    hr = pUiaGetPatternProvider(node, UIA_TogglePatternId, &obj);
    ok(hr == S_OK && obj, "pUiaGetPatternProvider(Toggle) %#lx %p\n", hr, obj);
    if (obj)
    {
        hr = pTogglePattern_Toggle(obj);
        ok(hr == S_OK && a.do_default == 1, "Toggle %#lx %d\n", hr, a.do_default);
        hr = pInvokePattern_Invoke(obj);
        ok(hr == E_INVALIDARG && a.do_default == 1, "wrong pattern function %#lx\n", hr);
        ok(pUiaPatternRelease(obj), "UiaPatternRelease\n");
    }
    obj = (HUIAPATTERNOBJECT)(ULONG_PTR)1;
    hr = pUiaGetPatternProvider(node, UIA_InvokePatternId, &obj);
    ok(hr == S_OK && !obj, "unsupported pattern: %#lx %p\n", hr, obj);
    obj = (HUIAPATTERNOBJECT)(ULONG_PTR)1;
    hr = pUiaGetPatternProvider(node, 99999, &obj);
    ok(hr == E_INVALIDARG && !obj, "bad id: %#lx %p\n", hr, obj);
    hr = pUiaGetPatternProvider(NULL, UIA_TogglePatternId, &obj);
    ok(hr == E_INVALIDARG, "null node %#lx\n", hr);
    UiaNodeRelease(node);
    IRawElementProviderSimple_Release(p);

    /* value */
    acc_init(&a, ROLE_SYSTEM_TEXT, STATE_SYSTEM_FOCUSABLE);
    lstrcpyW(a.value, L"abc");
    p = make_prov(&a);
    hr = UiaNodeFromProvider(p, &node);
    ok(hr == S_OK, "node %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        VariantInit(&v);
        hr = UiaGetPropertyValue(node, UIA_ValueValuePropertyId, &v);
        ok(hr == S_OK && V_VT(&v) == VT_BSTR && !lstrcmpW(V_BSTR(&v), L"abc"), "Value hr %#lx vt %d\n", hr, V_VT(&v));
        VariantClear(&v);
        obj = NULL;
        hr = pUiaGetPatternProvider(node, UIA_ValuePatternId, &obj);
        ok(hr == S_OK && obj, "Value pattern %#lx\n", hr);
        if (obj)
        {
            hr = pValuePattern_SetValue(obj, L"xyz");
            ok(hr == S_OK && !lstrcmpW(a.value, L"xyz"), "SetValue %#lx %s\n", hr, wine_dbgstr_w(a.value));
            pUiaPatternRelease(obj);
        }
        UiaNodeRelease(node);
    }
    IRawElementProviderSimple_Release(p);

    /* expand collapse and selection item */
    acc_init(&a, ROLE_SYSTEM_OUTLINEITEM, STATE_SYSTEM_COLLAPSED | STATE_SYSTEM_SELECTABLE | STATE_SYSTEM_SELECTED);
    p = make_prov(&a);
    hr = UiaNodeFromProvider(p, &node);
    ok(hr == S_OK, "node %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        VariantInit(&v);
        hr = UiaGetPropertyValue(node, UIA_ExpandCollapseExpandCollapseStatePropertyId, &v);
        ok(hr == S_OK && V_VT(&v) == VT_I4 && V_I4(&v) == ExpandCollapseState_Collapsed, "ECState hr %#lx vt %d\n", hr, V_VT(&v));
        VariantClear(&v);
        hr = UiaGetPropertyValue(node, UIA_SelectionItemIsSelectedPropertyId, &v);
        ok(hr == S_OK && V_VT(&v) == VT_BOOL && V_BOOL(&v), "IsSelected hr %#lx vt %d\n", hr, V_VT(&v));
        VariantClear(&v);
        obj = NULL;
        hr = pUiaGetPatternProvider(node, UIA_ExpandCollapsePatternId, &obj);
        ok(hr == S_OK && obj, "EC pattern %#lx\n", hr);
        if (obj)
        {
            hr = pExpandCollapsePattern_Expand(obj);
            ok(hr == S_OK && a.do_default == 1, "Expand %#lx %d\n", hr, a.do_default);
            hr = pExpandCollapsePattern_Collapse(obj);
            ok(hr == S_OK && a.do_default == 1, "Collapse on collapsed %#lx %d\n", hr, a.do_default);
            pUiaPatternRelease(obj);
        }
        obj = NULL;
        hr = pUiaGetPatternProvider(node, UIA_SelectionItemPatternId, &obj);
        ok(hr == S_OK && obj, "SI pattern %#lx\n", hr);
        if (obj)
        {
            hr = pSelectionItemPattern_Select(obj);
            ok(hr == S_OK && a.select_flags == (SELFLAG_TAKEFOCUS | SELFLAG_TAKESELECTION), "Select %#lx %#lx\n", hr, a.select_flags);
            hr = pSelectionItemPattern_AddToSelection(obj);
            ok(hr == S_OK && a.select_flags == SELFLAG_ADDSELECTION, "Add %#lx\n", hr);
            hr = pSelectionItemPattern_RemoveFromSelection(obj);
            ok(hr == S_OK && a.select_flags == SELFLAG_REMOVESELECTION, "Remove %#lx\n", hr);
            pUiaPatternRelease(obj);
        }
        UiaNodeRelease(node);
    }
    IRawElementProviderSimple_Release(p);
}

START_TEST(UiaMsaaPatterns)
{
    WNDCLASSW wc = { 0 };
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(hr == S_OK, "CoInitializeEx %#lx\n", hr);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"UiaMsaaPatternsCls";
    RegisterClassW(&wc);
    g_hwnd = CreateWindowW(wc.lpszClassName, L"p", WS_OVERLAPPEDWINDOW, 0, 0, 100, 100, NULL, NULL, wc.hInstance, NULL);
    ok(!!g_hwnd, "window\n");

    test_matrix();
    test_invoke();
    test_value();
    test_toggle();
    test_expcol();
    test_selitem();
    test_client_availability();
    test_client_patterns();

    DestroyWindow(g_hwnd);
    CoUninitialize();
}
