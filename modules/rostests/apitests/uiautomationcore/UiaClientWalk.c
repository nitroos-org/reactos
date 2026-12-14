/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the UI Automation client: ElementFromPoint, FindFirst with property conditions and
 *              tree walkers (what System.Windows.Automation from .NET needs)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Expected results here are the documented behaviour of IUIAutomation; the Windows 10 values of the element
 * order and control types are VERIFY ON ORACLE and are not asserted.
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>
#include <initguid.h>
#include <uiautomation.h>
#include <stdlib.h>

static HWND g_top, g_static, g_edit, g_button;

/* A fragment root with three children: Alpha (Button), Beta (Edit), Gamma (Button). */
#define CHILD_COUNT 3
struct prov
{
    IRawElementProviderSimple simple;
    IRawElementProviderFragment frag;
    IRawElementProviderFragmentRoot root;
    int idx; /* 0 = the root, 1..CHILD_COUNT = the children */
};

static struct prov provs[CHILD_COUNT + 1];
static const WCHAR *child_names[] = { NULL, L"Alpha", L"Beta", L"Gamma" };
static const WCHAR *child_classes[] = { NULL, L"WalkAlpha", L"WalkBeta", L"WalkGamma" };
static const int child_types[] = { 0, UIA_ButtonControlTypeId, UIA_EditControlTypeId, UIA_ButtonControlTypeId };

static struct prov *from_simple(IRawElementProviderSimple *i) { return CONTAINING_RECORD(i, struct prov, simple); }
static struct prov *from_frag(IRawElementProviderFragment *i) { return CONTAINING_RECORD(i, struct prov, frag); }
static struct prov *from_root(IRawElementProviderFragmentRoot *i) { return CONTAINING_RECORD(i, struct prov, root); }

static HRESULT WINAPI Simple_QueryInterface(IRawElementProviderSimple *iface, REFIID riid, void **ppv)
{
    struct prov *p = from_simple(iface);

    *ppv = NULL;
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IRawElementProviderSimple))
        *ppv = &p->simple;
    else if (IsEqualIID(riid, &IID_IRawElementProviderFragment))
        *ppv = &p->frag;
    else if (IsEqualIID(riid, &IID_IRawElementProviderFragmentRoot) && !p->idx)
        *ppv = &p->root;
    else
        return E_NOINTERFACE;
    IRawElementProviderSimple_AddRef(iface);
    return S_OK;
}

static ULONG WINAPI Simple_AddRef(IRawElementProviderSimple *iface) { return 2; }
static ULONG WINAPI Simple_Release(IRawElementProviderSimple *iface) { return 1; }

static HRESULT WINAPI Simple_get_ProviderOptions(IRawElementProviderSimple *iface, enum ProviderOptions *ret)
{
    *ret = ProviderOptions_ServerSideProvider;
    return S_OK;
}

static HRESULT WINAPI Simple_GetPatternProvider(IRawElementProviderSimple *iface, PATTERNID id, IUnknown **ret)
{
    *ret = NULL;
    return S_OK;
}

static HRESULT WINAPI Simple_GetPropertyValue(IRawElementProviderSimple *iface, PROPERTYID id, VARIANT *ret)
{
    struct prov *p = from_simple(iface);

    VariantInit(ret);
    if (!p->idx)
        return S_OK;
    switch (id)
    {
    case UIA_ControlTypePropertyId:
        V_VT(ret) = VT_I4;
        V_I4(ret) = child_types[p->idx];
        break;
    case UIA_NamePropertyId:
        V_VT(ret) = VT_BSTR;
        V_BSTR(ret) = SysAllocString(child_names[p->idx]);
        break;
    case UIA_IsContentElementPropertyId:
        /* Beta is a control but not content: the content view walker skips it, the control view one does not */
        if (p->idx == 2)
        {
            V_VT(ret) = VT_BOOL;
            V_BOOL(ret) = VARIANT_FALSE;
        }
        break;
    case UIA_ClassNamePropertyId:
        V_VT(ret) = VT_BSTR;
        V_BSTR(ret) = SysAllocString(child_classes[p->idx]);
        break;
    }
    return S_OK;
}

static HRESULT WINAPI Simple_get_HostRawElementProvider(IRawElementProviderSimple *iface,
        IRawElementProviderSimple **ret)
{
    struct prov *p = from_simple(iface);

    *ret = NULL;
    if (!p->idx)
        return UiaHostProviderFromHwnd(g_top, ret);
    return S_OK;
}

static IRawElementProviderSimpleVtbl SimpleVtbl =
{
    Simple_QueryInterface, Simple_AddRef, Simple_Release, Simple_get_ProviderOptions,
    Simple_GetPatternProvider, Simple_GetPropertyValue, Simple_get_HostRawElementProvider,
};

static HRESULT WINAPI Frag_QueryInterface(IRawElementProviderFragment *iface, REFIID riid, void **ppv)
{
    return Simple_QueryInterface(&from_frag(iface)->simple, riid, ppv);
}
static ULONG WINAPI Frag_AddRef(IRawElementProviderFragment *iface) { return 2; }
static ULONG WINAPI Frag_Release(IRawElementProviderFragment *iface) { return 1; }

static HRESULT WINAPI Frag_Navigate(IRawElementProviderFragment *iface, enum NavigateDirection dir,
        IRawElementProviderFragment **ret)
{
    struct prov *p = from_frag(iface);
    int target = -1;

    *ret = NULL;
    switch (dir)
    {
    case NavigateDirection_Parent:
        if (p->idx)
            target = 0;
        break;
    case NavigateDirection_FirstChild:
        if (!p->idx)
            target = 1;
        break;
    case NavigateDirection_LastChild:
        if (!p->idx)
            target = CHILD_COUNT;
        break;
    case NavigateDirection_NextSibling:
        if (p->idx && p->idx < CHILD_COUNT)
            target = p->idx + 1;
        break;
    case NavigateDirection_PreviousSibling:
        if (p->idx > 1)
            target = p->idx - 1;
        break;
    default:
        break;
    }
    if (target >= 0)
    {
        *ret = &provs[target].frag;
        IRawElementProviderFragment_AddRef(*ret);
    }
    return S_OK;
}

static HRESULT WINAPI Frag_GetRuntimeId(IRawElementProviderFragment *iface, SAFEARRAY **ret)
{
    struct prov *p = from_frag(iface);
    LONG idx, val[2] = { 5, 0x7100 + p->idx };

    *ret = NULL;
    if (!p->idx)
        return S_OK;
    if (!(*ret = SafeArrayCreateVector(VT_I4, 0, 2)))
        return E_OUTOFMEMORY;
    for (idx = 0; idx < 2; idx++)
        SafeArrayPutElement(*ret, &idx, &val[idx]);
    return S_OK;
}

static HRESULT WINAPI Frag_get_BoundingRectangle(IRawElementProviderFragment *iface, struct UiaRect *ret)
{
    memset(ret, 0, sizeof(*ret));
    return S_OK;
}

static HRESULT WINAPI Frag_GetEmbeddedFragmentRoots(IRawElementProviderFragment *iface, SAFEARRAY **ret)
{
    *ret = NULL;
    return S_OK;
}

static HRESULT WINAPI Frag_SetFocus(IRawElementProviderFragment *iface) { return S_OK; }

static HRESULT WINAPI Frag_get_FragmentRoot(IRawElementProviderFragment *iface, IRawElementProviderFragmentRoot **ret)
{
    *ret = &provs[0].root;
    IRawElementProviderFragmentRoot_AddRef(*ret);
    return S_OK;
}

static IRawElementProviderFragmentVtbl FragVtbl =
{
    Frag_QueryInterface, Frag_AddRef, Frag_Release, Frag_Navigate, Frag_GetRuntimeId, Frag_get_BoundingRectangle,
    Frag_GetEmbeddedFragmentRoots, Frag_SetFocus, Frag_get_FragmentRoot,
};

static HRESULT WINAPI Root_QueryInterface(IRawElementProviderFragmentRoot *iface, REFIID riid, void **ppv)
{
    return Simple_QueryInterface(&from_root(iface)->simple, riid, ppv);
}
static ULONG WINAPI Root_AddRef(IRawElementProviderFragmentRoot *iface) { return 2; }
static ULONG WINAPI Root_Release(IRawElementProviderFragmentRoot *iface) { return 1; }

static HRESULT WINAPI Root_ElementProviderFromPoint(IRawElementProviderFragmentRoot *iface, double x, double y,
        IRawElementProviderFragment **ret)
{
    *ret = NULL;
    return S_OK;
}

static HRESULT WINAPI Root_GetFocus(IRawElementProviderFragmentRoot *iface, IRawElementProviderFragment **ret)
{
    *ret = NULL;
    return S_OK;
}

static IRawElementProviderFragmentRootVtbl RootVtbl =
{
    Root_QueryInterface, Root_AddRef, Root_Release, Root_ElementProviderFromPoint, Root_GetFocus,
};

static void init_providers(void)
{
    int i;

    for (i = 0; i <= CHILD_COUNT; i++)
    {
        provs[i].simple.lpVtbl = &SimpleVtbl;
        provs[i].frag.lpVtbl = &FragVtbl;
        provs[i].root.lpVtbl = &RootVtbl;
        provs[i].idx = i;
    }
}

static LRESULT CALLBACK walk_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_GETOBJECT && lp == UiaRootObjectId && hwnd == g_top)
        return UiaReturnRawElementProvider(hwnd, wp, lp, &provs[0].simple);
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static BOOL create_windows_impl(void)
{
    WNDCLASSW wc = { 0 };

    wc.lpfnWndProc = walk_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"UiaWalkTop";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&wc);

    g_top = CreateWindowW(L"UiaWalkTop", L"UiaWalk", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 20, 20, 400, 300,
                          NULL, NULL, wc.hInstance, NULL);
    if (!g_top)
        return FALSE;
    g_static = CreateWindowW(L"Static", L"Alpha", WS_CHILD | WS_VISIBLE, 10, 10, 100, 30, g_top, NULL, wc.hInstance, NULL);
    g_edit = CreateWindowW(L"Edit", L"text", WS_CHILD | WS_VISIBLE | WS_BORDER, 10, 60, 200, 30, g_top, NULL, wc.hInstance, NULL);
    g_button = CreateWindowW(L"Button", L"OK", WS_CHILD | WS_VISIBLE, 10, 110, 80, 30, g_top, NULL, wc.hInstance, NULL);
    ShowWindow(g_top, SW_SHOW);
    UpdateWindow(g_top);
    return g_static && g_edit && g_button;
}

static HANDLE g_ready, g_quit, g_thread;

/* The windows live on their own thread: a client on the thread of the window would get the provider unwrapped. */
static DWORD WINAPI window_thread(void *arg)
{
    MSG msg;
    BOOL created = create_windows_impl();

    SetEvent(g_ready);
    if (!created)
        return 1;
    while (MsgWaitForMultipleObjects(1, &g_quit, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1)
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            DispatchMessageW(&msg);
    DestroyWindow(g_top);
    return 0;
}

static BOOL create_windows(void)
{
    g_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_quit = CreateEventW(NULL, TRUE, FALSE, NULL);
    g_thread = CreateThread(NULL, 0, window_thread, NULL, 0, NULL);
    WaitForSingleObject(g_ready, 10000);
    return g_top && g_static && g_edit && g_button;
}

static HWND elem_hwnd(IUIAutomationElement *elem)
{
    UIA_HWND h = NULL;

    if (!elem)
        return NULL;
    IUIAutomationElement_get_CurrentNativeWindowHandle(elem, &h);
    return (HWND)h;
}

/*
 * A window handle with bit 31 set: the handle of a window is the index of its slot and a generation that every
 * destroy of the slot counts up, so a window made and destroyed over and over reaches such a value without luck
 * (about 32768 rounds). The client must get back the handle that CreateWindow returned, bit for bit.
 */
static HWND create_high_handle_window(void)
{
    DWORD start = GetTickCount();
    HWND hwnd;
    UINT i;

    for (i = 0; i < 70000; i++)
    {
        hwnd = CreateWindowW(L"Static", L"High", WS_POPUP, 0, 0, 10, 10, NULL, NULL, GetModuleHandleW(NULL), NULL);
        if (!hwnd)
            return NULL;
        if (HandleToUlong(hwnd) & 0x80000000)
            return hwnd;
        DestroyWindow(hwnd);
        if (GetTickCount() - start > 120000)
            break;
    }
    return NULL;
}

static void test_high_handle(IUIAutomation *uia)
{
    IUIAutomationElement *elem = NULL;
    UIA_HWND got = NULL;
    HWND hwnd;
    HRESULT hr;

    hwnd = create_high_handle_window();
    if (!hwnd)
    {
        skip("no window handle with bit 31 set after a window was made and destroyed many times\n");
        return;
    }
    trace("window handle %p\n", hwnd);

    hr = IUIAutomation_ElementFromHandle(uia, (UIA_HWND)hwnd, &elem);
    ok(hr == S_OK, "ElementFromHandle returned %#lx\n", hr);
    if (elem)
    {
        hr = IUIAutomationElement_get_CurrentNativeWindowHandle(elem, &got);
        ok(hr == S_OK, "CurrentNativeWindowHandle returned %#lx\n", hr);
        ok(HandleToUlong(got) == HandleToUlong(hwnd), "got %p, expected %p (32 bits)\n", got, hwnd);
        ok(got == (UIA_HWND)hwnd, "got %p, expected %p\n", got, hwnd);
        IUIAutomationElement_Release(elem);
    }
    DestroyWindow(hwnd);
}

static void test_from_point(IUIAutomation *uia)
{
    IUIAutomationElement *elem;
    POINT pt;
    RECT rc;
    HRESULT hr;

    GetWindowRect(g_edit, &rc);
    pt.x = (rc.left + rc.right) / 2;
    pt.y = (rc.top + rc.bottom) / 2;
    elem = NULL;
    hr = IUIAutomation_ElementFromPoint(uia, pt, &elem);
    ok(hr == S_OK, "ElementFromPoint returned %#lx\n", hr);
    ok(elem != NULL, "no element\n");
    ok(elem_hwnd(elem) == g_edit, "got %p, expected %p\n", elem_hwnd(elem), g_edit);
    if (elem)
        IUIAutomationElement_Release(elem);

    GetWindowRect(g_button, &rc);
    pt.x = (rc.left + rc.right) / 2;
    pt.y = (rc.top + rc.bottom) / 2;
    elem = NULL;
    hr = IUIAutomation_ElementFromPoint(uia, pt, &elem);
    ok(hr == S_OK, "ElementFromPoint returned %#lx\n", hr);
    ok(elem_hwnd(elem) == g_button, "got %p, expected %p\n", elem_hwnd(elem), g_button);
    if (elem)
        IUIAutomationElement_Release(elem);
}

static BSTR elem_name(IUIAutomationElement *elem)
{
    BSTR name = NULL;

    if (elem)
        IUIAutomationElement_get_CurrentName(elem, &name);
    return name;
}

static void check_name(IUIAutomationElement *elem, const WCHAR *expected, const char *what)
{
    BSTR name = elem_name(elem);

    ok(expected ? (elem != NULL && name && !wcscmp(name, expected)) : elem == NULL,
       "%s: got %ls, expected %ls\n", what, name ? name : (elem ? L"(null)" : L"no element"),
       expected ? expected : L"no element");
    SysFreeString(name);
}

static void find_check(IUIAutomationElement *top, IUIAutomationCondition *cond, enum TreeScope scope,
        const WCHAR *expected, const char *what)
{
    IUIAutomationElement *found = (IUIAutomationElement *)(ULONG_PTR)1;
    HRESULT hr = IUIAutomationElement_FindFirst(top, scope, cond, &found);

    ok(hr == S_OK, "%s: FindFirst returned %#lx\n", what, hr);
    if (hr != S_OK)
        return;
    check_name(found, expected, what);
    if (found)
        IUIAutomationElement_Release(found);
}

static IUIAutomationCondition *prop_cond(IUIAutomation *uia, PROPERTYID prop, VARIANT v,
        enum PropertyConditionFlags flags, const char *what)
{
    IUIAutomationCondition *cond = NULL;
    HRESULT hr = IUIAutomation_CreatePropertyConditionEx(uia, prop, v, flags, &cond);

    ok(hr == S_OK, "%s: CreatePropertyConditionEx returned %#lx\n", what, hr);
    return cond;
}

static void test_find(IUIAutomation *uia, IUIAutomationElement *top)
{
    IUIAutomationCondition *cond;
    VARIANT v;
    HRESULT hr;

    V_VT(&v) = VT_BSTR;
    V_BSTR(&v) = SysAllocString(L"Beta");
    if ((cond = prop_cond(uia, UIA_NamePropertyId, v, PropertyConditionFlags_None, "Name")))
    {
        find_check(top, cond, TreeScope_Children, L"Beta", "Name=Beta");
        find_check(top, cond, TreeScope_Descendants, L"Beta", "Name=Beta descendants");
        IUIAutomationCondition_Release(cond);
    }
    VariantClear(&v);

    V_VT(&v) = VT_BSTR;
    V_BSTR(&v) = SysAllocString(L"beta");
    if ((cond = prop_cond(uia, UIA_NamePropertyId, v, PropertyConditionFlags_None, "Name case")))
    {
        find_check(top, cond, TreeScope_Children, NULL, "Name=beta is case sensitive");
        IUIAutomationCondition_Release(cond);
    }
    if ((cond = prop_cond(uia, UIA_NamePropertyId, v, PropertyConditionFlags_IgnoreCase, "Name ignore case")))
    {
        find_check(top, cond, TreeScope_Children, L"Beta", "Name=beta ignoring case");
        IUIAutomationCondition_Release(cond);
    }
    VariantClear(&v);

    V_VT(&v) = VT_BSTR;
    V_BSTR(&v) = SysAllocString(L"WalkGamma");
    if ((cond = prop_cond(uia, UIA_ClassNamePropertyId, v, PropertyConditionFlags_None, "ClassName")))
    {
        find_check(top, cond, TreeScope_Children, L"Gamma", "ClassName=WalkGamma");
        IUIAutomationCondition_Release(cond);
    }
    VariantClear(&v);

    V_VT(&v) = VT_I4;
    V_I4(&v) = UIA_EditControlTypeId;
    if ((cond = prop_cond(uia, UIA_ControlTypePropertyId, v, PropertyConditionFlags_None, "ControlType")))
    {
        find_check(top, cond, TreeScope_Children, L"Beta", "ControlType=Edit");
        IUIAutomationCondition_Release(cond);
    }

    /* The condition is checked against the element itself for TreeScope_Element. */
    V_VT(&v) = VT_I4;
    V_I4(&v) = UIA_ButtonControlTypeId;
    if ((cond = prop_cond(uia, UIA_ControlTypePropertyId, v, PropertyConditionFlags_None, "ControlType Button")))
    {
        find_check(top, cond, TreeScope_Children, L"Alpha", "ControlType=Button finds the first");
        IUIAutomationCondition_Release(cond);
    }

    /* Wrong value type for the property is refused when the condition is made. */
    V_VT(&v) = VT_I4;
    V_I4(&v) = 5;
    cond = NULL;
    hr = IUIAutomation_CreatePropertyCondition(uia, UIA_ClassNamePropertyId, v, &cond);
    ok(hr == E_INVALIDARG, "CreatePropertyCondition(ClassName, VT_I4) returned %#lx\n", hr);
    V_VT(&v) = VT_BSTR;
    V_BSTR(&v) = SysAllocString(L"x");
    hr = IUIAutomation_CreatePropertyCondition(uia, UIA_ControlTypePropertyId, v, &cond);
    ok(hr == E_INVALIDARG, "CreatePropertyCondition(ControlType, VT_BSTR) returned %#lx\n", hr);
    VariantClear(&v);
}

enum walk_op { OP_FIRST, OP_LAST, OP_NEXT, OP_PREV };

static void walk_check(IUIAutomationTreeWalker *walker, IUIAutomationElement *from, enum walk_op op,
        const WCHAR *expected, const char *what, IUIAutomationElement **out)
{
    IUIAutomationElement *res = (IUIAutomationElement *)(ULONG_PTR)1;
    HRESULT hr;

    switch (op)
    {
    case OP_FIRST: hr = IUIAutomationTreeWalker_GetFirstChildElement(walker, from, &res); break;
    case OP_LAST: hr = IUIAutomationTreeWalker_GetLastChildElement(walker, from, &res); break;
    case OP_NEXT: hr = IUIAutomationTreeWalker_GetNextSiblingElement(walker, from, &res); break;
    default: hr = IUIAutomationTreeWalker_GetPreviousSiblingElement(walker, from, &res); break;
    }

    ok(hr == S_OK, "%s: returned %#lx\n", what, hr);
    if (hr != S_OK)
        res = NULL;
    check_name(res, expected, what);
    if (out)
        *out = res;
    else if (res)
        IUIAutomationElement_Release(res);
}

static void test_walker(IUIAutomation *uia, IUIAutomationElement *top)
{
    IUIAutomationTreeWalker *walker;
    IUIAutomationElement *a, *b, *c;
    IUIAutomationCondition *cond;
    VARIANT v;
    HRESULT hr;

    hr = IUIAutomation_get_ControlViewWalker(uia, &walker);
    ok(hr == S_OK, "get_ControlViewWalker returned %#lx\n", hr);
    if (FAILED(hr))
        return;

    a = b = c = NULL;
    walk_check(walker, top, OP_FIRST, L"Alpha", "first child", &a);
    if (a)
        walk_check(walker, a, OP_NEXT, L"Beta", "next of Alpha", &b);
    if (b)
        walk_check(walker, b, OP_NEXT, L"Gamma", "next of Beta", &c);
    if (c)
    {
        walk_check(walker, c, OP_NEXT, NULL, "next of Gamma", NULL);
        walk_check(walker, c, OP_PREV, L"Beta", "previous of Gamma", NULL);
        IUIAutomationElement_Release(c);
    }
    if (b)
    {
        walk_check(walker, b, OP_PREV, L"Alpha", "previous of Beta", NULL);
        IUIAutomationElement_Release(b);
    }
    if (a)
    {
        walk_check(walker, a, OP_PREV, NULL, "previous of Alpha", NULL);
        IUIAutomationElement_Release(a);
    }
    walk_check(walker, top, OP_LAST, L"Gamma", "last child", NULL);
    IUIAutomationTreeWalker_Release(walker);

    /* The content view walker leaves out Beta (IsContentElement is FALSE), the control view walker above keeps it. */
    hr = IUIAutomation_get_ContentViewWalker(uia, &walker);
    ok(hr == S_OK, "get_ContentViewWalker returned %#lx\n", hr);
    ok(walker != NULL, "get_ContentViewWalker returned no walker\n");
    if (SUCCEEDED(hr) && walker)
    {
        a = c = NULL;
        walk_check(walker, top, OP_FIRST, L"Alpha", "content first child", &a);
        if (a)
        {
            walk_check(walker, a, OP_NEXT, L"Gamma", "content next of Alpha", &c);
            IUIAutomationElement_Release(a);
        }
        if (c)
        {
            walk_check(walker, c, OP_NEXT, NULL, "content next of Gamma", NULL);
            walk_check(walker, c, OP_PREV, L"Alpha", "content previous of Gamma", NULL);
            IUIAutomationElement_Release(c);
        }
        walk_check(walker, top, OP_LAST, L"Gamma", "content last child", NULL);
        IUIAutomationTreeWalker_Release(walker);
    }

    hr = IUIAutomation_get_ContentViewCondition(uia, &cond);
    ok(hr == S_OK, "get_ContentViewCondition returned %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        IUIAutomationNotCondition *not_cond = NULL;

        hr = IUIAutomationCondition_QueryInterface(cond, &IID_IUIAutomationNotCondition, (void **)&not_cond);
        ok(hr == S_OK, "the content view condition is not a Not condition: %#lx\n", hr);
        if (not_cond)
            IUIAutomationNotCondition_Release(not_cond);
        IUIAutomationCondition_Release(cond);
    }

    /* A walker whose condition skips the Edit: the siblings that match are returned in order. */
    V_VT(&v) = VT_I4;
    V_I4(&v) = UIA_ButtonControlTypeId;
    if (!(cond = prop_cond(uia, UIA_ControlTypePropertyId, v, PropertyConditionFlags_None, "walker ControlType")))
        return;
    hr = IUIAutomation_CreateTreeWalker(uia, cond, &walker);
    ok(hr == S_OK, "CreateTreeWalker returned %#lx\n", hr);
    IUIAutomationCondition_Release(cond);
    if (FAILED(hr))
        return;

    a = c = NULL;
    walk_check(walker, top, OP_FIRST, L"Alpha", "button walker first child", &a);
    if (a)
    {
        walk_check(walker, a, OP_NEXT, L"Gamma", "button walker next of Alpha", &c);
        IUIAutomationElement_Release(a);
    }
    if (c)
    {
        walk_check(walker, c, OP_NEXT, NULL, "button walker next of Gamma", NULL);
        walk_check(walker, c, OP_PREV, L"Alpha", "button walker previous of Gamma", NULL);
        IUIAutomationElement_Release(c);
    }
    walk_check(walker, top, OP_LAST, L"Gamma", "button walker last child", NULL);
    IUIAutomationTreeWalker_Release(walker);

    /* A condition nothing meets: no child and no error. */
    V_VT(&v) = VT_I4;
    V_I4(&v) = UIA_ListControlTypeId;
    if (!(cond = prop_cond(uia, UIA_ControlTypePropertyId, v, PropertyConditionFlags_None, "walker ControlType List")))
        return;
    hr = IUIAutomation_CreateTreeWalker(uia, cond, &walker);
    IUIAutomationCondition_Release(cond);
    if (SUCCEEDED(hr))
    {
        walk_check(walker, top, OP_FIRST, NULL, "list walker first child", NULL);
        walk_check(walker, top, OP_LAST, NULL, "list walker last child", NULL);
        IUIAutomationTreeWalker_Release(walker);
    }
}

START_TEST(UiaClientWalk)
{
    IUIAutomation *uia = NULL;
    IUIAutomationElement *top = NULL;
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx failed: %#lx\n", hr);
    hr = CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&uia);
    if (FAILED(hr))
    {
        skip("IUIAutomation not available: %#lx\n", hr);
        goto done;
    }
    init_providers();
    if (!create_windows())
    {
        skip("test windows not created\n");
        goto done;
    }

    hr = IUIAutomation_ElementFromHandle(uia, (UIA_HWND)g_top, &top);
    ok(hr == S_OK, "ElementFromHandle returned %#lx\n", hr);
    if (top)
    {
        test_from_point(uia);
        test_high_handle(uia);
        /*
         * The children of the window element are the provider's elements followed by the visible child windows;
         * the search and walker rows below are about the provider's tree, so the child windows go away first.
         */
        ShowWindow(g_static, SW_HIDE);
        ShowWindow(g_edit, SW_HIDE);
        ShowWindow(g_button, SW_HIDE);
        test_find(uia, top);
        test_walker(uia, top);
        IUIAutomationElement_Release(top);
    }
    SetEvent(g_quit);
    WaitForSingleObject(g_thread, 5000);

done:
    if (uia)
        IUIAutomation_Release(uia);
    CoUninitialize();
}
