/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A client checks the values the node of a window returns before it uses them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The provider of a window lives in the process of the window, and the client talks to it through a node object that
 * the window returns for WM_GETOBJECT. That object is not a public interface (IWineUiaNode here), so this program is
 * specific to this uiautomationcore. A window of this program returns a node of its own, which answers with values of
 * a wrong type or arrays that are too short: such a value counts as not supplied.
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>
#include <oleauto.h>
#include <oleacc.h>
#include <initguid.h>
#include <uiautomation.h>

DEFINE_GUID(IID_TestNode, 0xbccb6799, 0xd831, 0x4057, 0xbd, 0x50, 0x64, 0x25, 0x82, 0x3f, 0xf1, 0xa3);
DEFINE_GUID(IID_TestProvider, 0x57865755, 0x6c05, 0x4522, 0x98, 0xdf, 0x4c, 0xa6, 0x58, 0xb7, 0x68, 0xef);

typedef struct TestProvider TestProvider;
typedef struct TestNode TestNode;

typedef struct
{
    HRESULT (WINAPI *QueryInterface)(TestProvider *iface, REFIID riid, void **out);
    ULONG (WINAPI *AddRef)(TestProvider *iface);
    ULONG (WINAPI *Release)(TestProvider *iface);
    HRESULT (WINAPI *get_prop_val)(TestProvider *iface, const void *prop_info, VARIANT *ret_val);
    HRESULT (WINAPI *get_prov_opts)(TestProvider *iface, int *out_opts);
    HRESULT (WINAPI *has_parent)(TestProvider *iface, BOOL *out_val);
    HRESULT (WINAPI *navigate)(TestProvider *iface, int nav_dir, VARIANT *ret_val);
    HRESULT (WINAPI *get_focus)(TestProvider *iface, LONG flags, VARIANT *ret_val);
    HRESULT (WINAPI *attach_event)(TestProvider *iface, LONG_PTR event);
    HRESULT (WINAPI *respond_to_win_event)(TestProvider *iface, DWORD win_event, ULONG hwnd, LONG obj_id, LONG child_id,
            void *sink);
    HRESULT (WINAPI *create_node_from_prov)(TestProvider *iface, LONG flags, VARIANT *ret_val);
} TestProviderVtbl;

typedef struct
{
    HRESULT (WINAPI *QueryInterface)(TestNode *iface, REFIID riid, void **out);
    ULONG (WINAPI *AddRef)(TestNode *iface);
    ULONG (WINAPI *Release)(TestNode *iface);
    HRESULT (WINAPI *get_provider)(TestNode *iface, int idx, TestProvider **out_prov);
    HRESULT (WINAPI *get_prop_val)(TestNode *iface, const GUID *prop_guid, VARIANT *ret_val);
    HRESULT (WINAPI *disconnect)(TestNode *iface);
    HRESULT (WINAPI *get_hwnd)(TestNode *iface, ULONG *out_hwnd);
    HRESULT (WINAPI *attach_event)(TestNode *iface, LONG proc_id, LONG event_cookie, void **ret_event);
} TestNodeVtbl;

struct TestProvider { const TestProviderVtbl *lpVtbl; };
struct TestNode { const TestNodeVtbl *lpVtbl; };

static HWND g_hwnd;
static HANDLE g_ready, g_quit;

/* what the node returns: for the property g_prop (GUID_NULL: for its first child) a value of the type g_vt; an array
   has g_count elements of the type g_array_vt */
static const GUID *volatile g_prop;
static volatile VARTYPE g_vt, g_array_vt;
static volatile ULONG g_count;
static volatile LONG g_asked;

static void make_value(VARIANT *v)
{
    LONG i;

    VariantInit(v);
    if (g_vt & VT_ARRAY)
    {
        SAFEARRAY *sa = SafeArrayCreateVector(g_array_vt, 0, g_count);

        for (i = 0; sa && i < (LONG)g_count; i++)
        {
            double d = 111.0 * (i + 1);
            int n = 111 * (i + 1);

            /* an integer of eight bytes has the bits of the double: whoever takes it for one gets a good rectangle */
            SafeArrayPutElement(sa, &i, g_array_vt == VT_I4 ? (void *)&n : (void *)&d);
        }
        V_ARRAY(v) = sa;
    }
    else if (g_vt == VT_R8)
        V_R8(v) = 1.0;
    else if (g_vt == VT_BSTR)
        V_BSTR(v) = SysAllocString(L"value");
    else if (g_vt == VT_BOOL)
        V_BOOL(v) = VARIANT_TRUE;
    else
        V_I4(v) = 7;
    V_VT(v) = g_vt;
}

static HRESULT WINAPI prov_QueryInterface(TestProvider *iface, REFIID riid, void **out)
{
    *out = NULL;
    if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_TestProvider))
        return E_NOINTERFACE;
    *out = iface;
    return S_OK;
}

/* static objects */
static ULONG WINAPI prov_AddRef(TestProvider *iface) { return 2; }
static ULONG WINAPI prov_Release(TestProvider *iface) { return 1; }

static HRESULT WINAPI prov_get_prop_val(TestProvider *iface, const void *prop_info, VARIANT *ret_val)
{
    VariantInit(ret_val);
    return S_OK;
}

static HRESULT WINAPI prov_get_prov_opts(TestProvider *iface, int *out_opts)
{
    *out_opts = ProviderOptions_ServerSideProvider;
    return S_OK;
}

static HRESULT WINAPI prov_has_parent(TestProvider *iface, BOOL *out_val)
{
    *out_val = FALSE;
    return S_OK;
}

static HRESULT WINAPI prov_navigate(TestProvider *iface, int nav_dir, VARIANT *ret_val)
{
    VariantInit(ret_val);
    if (nav_dir == NavigateDirection_FirstChild && g_prop == &GUID_NULL)
    {
        InterlockedIncrement(&g_asked);
        make_value(ret_val);
    }
    return S_OK;
}

static HRESULT WINAPI prov_get_focus(TestProvider *iface, LONG flags, VARIANT *ret_val)
{
    VariantInit(ret_val);
    return S_OK;
}

static HRESULT WINAPI prov_attach_event(TestProvider *iface, LONG_PTR event) { return S_OK; }

static HRESULT WINAPI prov_respond_to_win_event(TestProvider *iface, DWORD win_event, ULONG hwnd, LONG obj_id,
        LONG child_id, void *sink)
{
    return S_OK;
}

static HRESULT WINAPI prov_create_node_from_prov(TestProvider *iface, LONG flags, VARIANT *ret_val)
{
    VariantInit(ret_val);
    return S_OK;
}

static const TestProviderVtbl prov_vtbl =
{
    prov_QueryInterface, prov_AddRef, prov_Release, prov_get_prop_val, prov_get_prov_opts, prov_has_parent,
    prov_navigate, prov_get_focus, prov_attach_event, prov_respond_to_win_event, prov_create_node_from_prov
};
static TestProvider g_prov = { &prov_vtbl };

static HRESULT WINAPI node_QueryInterface(TestNode *iface, REFIID riid, void **out)
{
    *out = NULL;
    if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_TestNode))
        return E_NOINTERFACE;
    *out = iface;
    return S_OK;
}

static ULONG WINAPI node_AddRef(TestNode *iface) { return 2; }
static ULONG WINAPI node_Release(TestNode *iface) { return 1; }

static HRESULT WINAPI node_get_provider(TestNode *iface, int idx, TestProvider **out_prov)
{
    *out_prov = &g_prov;
    return S_OK;
}

static HRESULT WINAPI node_get_prop_val(TestNode *iface, const GUID *prop_guid, VARIANT *ret_val)
{
    VariantInit(ret_val);
    if (g_prop && IsEqualGUID(prop_guid, g_prop))
    {
        InterlockedIncrement(&g_asked);
        make_value(ret_val);
    }
    return S_OK;
}

static HRESULT WINAPI node_disconnect(TestNode *iface) { return S_OK; }

static HRESULT WINAPI node_get_hwnd(TestNode *iface, ULONG *out_hwnd)
{
    *out_hwnd = HandleToUlong(g_hwnd);
    return S_OK;
}

static HRESULT WINAPI node_attach_event(TestNode *iface, LONG proc_id, LONG event_cookie, void **ret_event)
{
    *ret_event = NULL;
    return S_OK;
}

static const TestNodeVtbl node_vtbl =
{
    node_QueryInterface, node_AddRef, node_Release, node_get_provider, node_get_prop_val, node_disconnect, node_get_hwnd,
    node_attach_event
};
static TestNode g_node = { &node_vtbl };

static LRESULT CALLBACK wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_GETOBJECT && (LONG)lp == UiaRootObjectId)
        return LresultFromObject(&IID_TestNode, wp, (IUnknown *)&g_node);
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static DWORD WINAPI window_thread(void *arg)
{
    WNDCLASSA wc = {0};
    MSG msg;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    wc.lpfnWndProc = wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "UiaNodeValues";
    RegisterClassA(&wc);
    g_hwnd = CreateWindowA("UiaNodeValues", "node", WS_POPUP | WS_VISIBLE, 200, 150, 300, 200, NULL, NULL,
            wc.hInstance, NULL);
    SetEvent(g_ready);
    while (MsgWaitForMultipleObjects(1, &g_quit, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0)
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageA(&msg);
    DestroyWindow(g_hwnd);
    CoUninitialize();
    return 0;
}

static void answer(const GUID *prop, VARTYPE vt, VARTYPE array_vt, ULONG count)
{
    g_vt = vt;
    g_array_vt = array_vt;
    g_count = count;
    g_asked = 0;
    g_prop = prop;
}

/* the rectangle is left, top, width and height: with less than four elements there is none */
static void test_rectangle(IUIAutomationElement *e)
{
    HRESULT hr;
    ULONG count;
    RECT r, wr;

    GetWindowRect(g_hwnd, &wr);
    for (count = 0; count <= 4; count++)
    {
        answer(&BoundingRectangle_Property_GUID, VT_R8 | VT_ARRAY, VT_R8, count);
        SetRect(&r, -1, -1, -1, -1);
        hr = IUIAutomationElement_get_CurrentBoundingRectangle(e, &r);
        ok(hr == S_OK, "%lu elements: get_CurrentBoundingRectangle returned %#lx\n", count, hr);
        ok(g_asked != 0, "%lu elements: the node was not asked\n", count);
        if (count == 4)
            ok(r.left == 111 && r.top == 222 && r.right == 111 + 333 && r.bottom == 222 + 444,
               "%lu elements: (%ld,%ld)-(%ld,%ld)\n", count, r.left, r.top, r.right, r.bottom);
        else
            ok(IsRectEmpty(&r) ? (!r.left && !r.top && !r.right && !r.bottom) : EqualRect(&r, &wr),
               "%lu elements: (%ld,%ld)-(%ld,%ld)\n", count, r.left, r.top, r.right, r.bottom);
    }

    /* four integers in a value that says it has doubles: of four bytes, and of eight, the size of a double */
    for (count = 0; count < 2; count++)
    {
        answer(&BoundingRectangle_Property_GUID, VT_R8 | VT_ARRAY, count ? VT_I8 : VT_I4, 4);
        SetRect(&r, -1, -1, -1, -1);
        hr = IUIAutomationElement_get_CurrentBoundingRectangle(e, &r);
        ok(hr == S_OK, "integers of %d bytes: get_CurrentBoundingRectangle returned %#lx\n", count ? 8 : 4, hr);
        ok(IsRectEmpty(&r) ? (!r.left && !r.top && !r.right && !r.bottom) : EqualRect(&r, &wr),
           "integers of %d bytes: (%ld,%ld)-(%ld,%ld)\n", count ? 8 : 4, r.left, r.top, r.right, r.bottom);
    }
}

/* a value of a wrong type is not supplied: the property has its default, of its own type */
static void test_types(IUIAutomationElement *e)
{
    static const struct
    {
        const char *name;
        const GUID *guid;
        PROPERTYID id;
        VARTYPE vt, array_vt, expect;
    } rows[] =
    {
        { "LabeledBy double", &LabeledBy_Property_GUID, UIA_LabeledByPropertyId, VT_R8, 0, VT_UNKNOWN },
        { "LabeledBy boolean", &LabeledBy_Property_GUID, UIA_LabeledByPropertyId, VT_BOOL, 0, VT_UNKNOWN },
        { "LabeledBy string", &LabeledBy_Property_GUID, UIA_LabeledByPropertyId, VT_BSTR, 0, VT_UNKNOWN },
        { "Culture string", &Culture_Property_GUID, UIA_CulturePropertyId, VT_BSTR, 0, VT_I4 },
        { "Culture integer", &Culture_Property_GUID, UIA_CulturePropertyId, VT_I4, 0, VT_I4 },
        { "ItemType integer", &ItemType_Property_GUID, UIA_ItemTypePropertyId, VT_I4, 0, VT_BSTR },
        { "ItemType string", &ItemType_Property_GUID, UIA_ItemTypePropertyId, VT_BSTR, 0, VT_BSTR },
        { "IsRequiredForForm double", &IsRequiredForForm_Property_GUID, UIA_IsRequiredForFormPropertyId, VT_R8, 0, VT_BOOL },
    };
    unsigned int i;
    HRESULT hr;
    VARIANT v;

    for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
    {
        answer(rows[i].guid, rows[i].vt, rows[i].array_vt, 0);
        VariantInit(&v);
        hr = IUIAutomationElement_GetCurrentPropertyValue(e, rows[i].id, &v);
        ok(hr == S_OK, "%s: GetCurrentPropertyValue returned %#lx\n", rows[i].name, hr);
        ok(g_asked != 0, "%s: the node was not asked\n", rows[i].name);
        ok(V_VT(&v) == rows[i].expect, "%s: the value has type %d, expected %d\n", rows[i].name, V_VT(&v), rows[i].expect);
        if (rows[i].expect == VT_UNKNOWN && V_VT(&v) == VT_UNKNOWN)
            ok(!V_UNKNOWN(&v), "%s: the element is not NULL\n", rows[i].name);
        if (rows[i].vt == VT_I4 && V_VT(&v) == VT_I4)
            ok(V_I4(&v) == 7, "%s: the value is %ld\n", rows[i].name, V_I4(&v));
        VariantClear(&v);
    }
}

/* the next node of a walk is an LRESULT in an integer: any other type is no node */
static void test_navigate(IUIAutomation *ui, IUIAutomationElement *e)
{
    static const VARTYPE types[] = { VT_EMPTY, VT_R8, VT_BOOL, VT_BSTR };
    IUIAutomationTreeWalker *walker = NULL;
    IUIAutomationElement *child;
    unsigned int i;
    HRESULT hr;

    hr = IUIAutomation_get_RawViewWalker(ui, &walker);
    ok(hr == S_OK && walker, "get_RawViewWalker returned %#lx\n", hr);
    if (!walker)
        return;

    for (i = 0; i < sizeof(types) / sizeof(types[0]); i++)
    {
        answer(&GUID_NULL, types[i], 0, 0);
        child = (IUIAutomationElement *)0xdeadbeef;
        hr = IUIAutomationTreeWalker_GetFirstChildElement(walker, e, &child);
        ok(hr == S_OK, "type %d: GetFirstChildElement returned %#lx\n", types[i], hr);
        ok(g_asked != 0, "type %d: the node was not asked\n", types[i]);
        ok(!child, "type %d: there is a child\n", types[i]);
        if (child && child != (IUIAutomationElement *)0xdeadbeef)
            IUIAutomationElement_Release(child);
    }
    IUIAutomationTreeWalker_Release(walker);
}

/* A provider of this process whose ControllerFor is an array of g_list_count elements of the type g_list_vt; the bits
   of g_list_null say which are NULL */
static VARTYPE g_list_vt;
static LONG g_list_count, g_list_null, g_list_refs = 1;

static HRESULT WINAPI list_QueryInterface(IRawElementProviderSimple *iface, REFIID riid, void **out)
{
    *out = NULL;
    if (!IsEqualIID(riid, &IID_IUnknown) && !IsEqualIID(riid, &IID_IRawElementProviderSimple))
        return E_NOINTERFACE;
    *out = iface;
    IRawElementProviderSimple_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI list_AddRef(IRawElementProviderSimple *iface) { return InterlockedIncrement(&g_list_refs); }
static ULONG WINAPI list_Release(IRawElementProviderSimple *iface) { return InterlockedDecrement(&g_list_refs); }

static HRESULT WINAPI list_get_ProviderOptions(IRawElementProviderSimple *iface, enum ProviderOptions *ret_val)
{
    *ret_val = ProviderOptions_ServerSideProvider;
    return S_OK;
}

static HRESULT WINAPI list_GetPatternProvider(IRawElementProviderSimple *iface, PATTERNID pattern_id, IUnknown **ret_val)
{
    *ret_val = NULL;
    return S_OK;
}

static HRESULT WINAPI list_GetPropertyValue(IRawElementProviderSimple *iface, PROPERTYID prop_id, VARIANT *ret_val)
{
    SAFEARRAY *sa;
    LONG i;

    VariantInit(ret_val);
    if (prop_id != UIA_ControllerForPropertyId)
        return S_OK;
    if (!(sa = SafeArrayCreateVector(g_list_vt, 0, g_list_count)))
        return E_OUTOFMEMORY;
    for (i = 0; i < g_list_count; i++)
    {
        LONGLONG zero = 0;

        if (g_list_vt != VT_UNKNOWN)
            SafeArrayPutElement(sa, &i, &zero);
        else if (!(g_list_null & (1 << i)))
            SafeArrayPutElement(sa, &i, iface);
    }
    V_VT(ret_val) = VT_UNKNOWN | VT_ARRAY;
    V_ARRAY(ret_val) = sa;
    return S_OK;
}

static HRESULT WINAPI list_get_HostRawElementProvider(IRawElementProviderSimple *iface,
        IRawElementProviderSimple **ret_val)
{
    *ret_val = NULL;
    return S_OK;
}

static IRawElementProviderSimpleVtbl list_vtbl =
{
    list_QueryInterface, list_AddRef, list_Release, list_get_ProviderOptions, list_GetPatternProvider,
    list_GetPropertyValue, list_get_HostRawElementProvider
};
static IRawElementProviderSimple g_list = { &list_vtbl };

/* an array of elements: entries that are NULL are left out, an array of another type is not supplied */
static void test_element_array(void)
{
    static const struct
    {
        VARTYPE vt;
        LONG count, null, expect; /* -1: not supplied */
    } rows[] =
    {
        { VT_UNKNOWN, 3, 0, 3 }, { VT_UNKNOWN, 1, 0, 1 }, { VT_UNKNOWN, 0, 0, 0 },
        { VT_UNKNOWN, 3, 2, 2 }, { VT_UNKNOWN, 3, 5, 1 }, { VT_UNKNOWN, 2, 3, 0 },
        { VT_I4, 2, 0, -1 }, { VT_I8, 2, 0, -1 }, { VT_I4, 0, 0, -1 },
    };
    LONG lbound, ubound;
    unsigned int i;
    HUIANODE node;
    HRESULT hr;
    VARIANT v;

    for (i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
    {
        g_list_vt = rows[i].vt;
        g_list_count = rows[i].count;
        g_list_null = rows[i].null;
        node = NULL;
        hr = UiaNodeFromProvider(&g_list, &node);
        ok(hr == S_OK && node, "row %u: UiaNodeFromProvider returned %#lx\n", i, hr);
        if (!node)
            continue;

        VariantInit(&v);
        hr = UiaGetPropertyValue(node, UIA_ControllerForPropertyId, &v);
        ok(hr == S_OK, "row %u: UiaGetPropertyValue returned %#lx\n", i, hr);
        if (rows[i].expect < 0)
            ok(!(V_VT(&v) & VT_ARRAY), "row %u: the value has type %#x\n", i, V_VT(&v));
        else
            ok(V_VT(&v) == (VT_UNKNOWN | VT_ARRAY), "row %u: the value has type %#x\n", i, V_VT(&v));
        if (V_VT(&v) == (VT_UNKNOWN | VT_ARRAY))
        {
            SafeArrayGetLBound(V_ARRAY(&v), 1, &lbound);
            SafeArrayGetUBound(V_ARRAY(&v), 1, &ubound);
            ok(ubound - lbound + 1 == rows[i].expect, "row %u: %ld elements, expected %ld\n", i, ubound - lbound + 1,
               rows[i].expect);
        }
        VariantClear(&v);
        UiaNodeRelease(node);
        ok(g_list_refs == 1, "row %u: %ld references to the provider are left\n", i, g_list_refs - 1);
        g_list_refs = 1;
    }
}

START_TEST(UiaNodeValues)
{
    IUIAutomation *ui = NULL;
    IUIAutomationElement *e = NULL;
    HANDLE thread;
    HRESULT hr;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    hr = CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&ui);
    if (FAILED(hr))
    {
        skip("no UI Automation: %#lx\n", hr);
        CoUninitialize();
        return;
    }

    g_ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    g_quit = CreateEventA(NULL, TRUE, FALSE, NULL);
    thread = CreateThread(NULL, 0, window_thread, NULL, 0, NULL);
    WaitForSingleObject(g_ready, 10000);

    hr = IUIAutomation_ElementFromHandle(ui, (UIA_HWND)g_hwnd, &e);
    ok(hr == S_OK && e, "ElementFromHandle returned %#lx\n", hr);
    if (e)
    {
        test_rectangle(e);
        test_types(e);
        test_navigate(ui, e);
        answer(NULL, VT_I4, 0, 0);
        IUIAutomationElement_Release(e);
    }

    SetEvent(g_quit);
    ok(WaitForSingleObject(thread, 10000) == WAIT_OBJECT_0, "the thread of the window did not end\n");
    CloseHandle(thread);
    CloseHandle(g_ready);
    CloseHandle(g_quit);
    IUIAutomation_Release(ui);

    test_element_array();
    CoUninitialize();
}
