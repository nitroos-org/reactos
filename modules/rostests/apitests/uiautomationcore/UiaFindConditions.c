/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the And and Or conditions, normalizing an element and the BuildCache lookups of IUIAutomation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10 (a window with two buttons "B1" and "B2", an edit and a static):
 * - And and Or take two conditions or an array; a NULL condition or result is E_POINTER; a native array with a negative
 *   count is E_INVALIDARG, one with a NULL pointer (also with count 0) or a NULL entry is E_POINTER; a SAFEARRAY must have
 *   one dimension and hold VT_UNKNOWN (else E_INVALIDARG), may start at any lower bound, a NULL entry or an entry that is
 *   not a condition is E_INVALIDARG; zero entries are allowed;
 * - the object is an IUIAutomationAndCondition (or Or), no other condition interface; ChildCount and both children getters
 *   work, the children are the same objects, GetChildren is a zero-based VT_UNKNOWN SAFEARRAY, the NULL arguments of the
 *   getters are E_POINTER; And() with no children matches everything, Or() nothing;
 * - NormalizeElement returns the element or its nearest ancestor that matches the condition of the walker (the control
 *   view walker: the element itself; a walker for windows: the window of a button); none matching gives
 *   UIA_E_ELEMENTNOTAVAILABLE and no element; a NULL element or result is E_POINTER;
 * - GetRootElementBuildCache and ElementFromHandleBuildCache return the same elements as the plain methods, with the
 *   cache filled; a NULL request or result is E_POINTER; no window handle or one that is not a window is
 *   UIA_E_ELEMENTNOTAVAILABLE.
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>
#include <oleauto.h>
#include <initguid.h>
#include <uiautomation.h>
#include <stdio.h>

static HWND g_top, g_b1, g_b2, g_e, g_s;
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
    wc.lpszClassName = "UiaFindTop";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassA(&wc);
    g_top = CreateWindowA("UiaFindTop", "T", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 400, 300, NULL, NULL, wc.hInstance, NULL);
    g_b1 = CreateWindowA("BUTTON", "B1", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 5, 5, 80, 25, g_top, NULL, wc.hInstance, NULL);
    g_b2 = CreateWindowA("BUTTON", "B2", WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 5, 40, 80, 25, g_top, NULL, wc.hInstance, NULL);
    g_e = CreateWindowA("EDIT", "E1", WS_CHILD | WS_VISIBLE | WS_BORDER, 5, 75, 80, 25, g_top, NULL, wc.hInstance, NULL);
    g_s = CreateWindowA("STATIC", "S1", WS_CHILD | WS_VISIBLE, 5, 110, 80, 25, g_top, NULL, wc.hInstance, NULL);
    SetEvent(g_ready);
    while (MsgWaitForMultipleObjects(1, &g_quit, FALSE, INFINITE, QS_ALLINPUT) != WAIT_OBJECT_0)
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    DestroyWindow(g_top);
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

static BOOL same(IUIAutomationElement *a, IUIAutomationElement *b)
{
    BOOL m = 77;
    HRESULT hr;

    if (!a || !b)
        return FALSE;
    hr = IUIAutomation_CompareElements(ui, a, b, &m);
    ok(hr == S_OK, "CompareElements returned %#lx\n", hr);
    return hr == S_OK && m == TRUE;
}

static IUIAutomationCondition *name_cond(const WCHAR *name)
{
    IUIAutomationCondition *c = NULL;
    VARIANT v;
    HRESULT hr;

    VariantInit(&v);
    V_VT(&v) = VT_BSTR;
    V_BSTR(&v) = SysAllocString(name);
    hr = IUIAutomation_CreatePropertyCondition(ui, UIA_NamePropertyId, v, &c);
    ok(hr == S_OK && c, "CreatePropertyCondition returned %#lx\n", hr);
    VariantClear(&v);
    return c;
}

static int count_children(IUIAutomationElement *root, IUIAutomationCondition *c, HWND *want, int want_count)
{
    IUIAutomationElementArray *arr = NULL;
    int n = -1, i, j, found = 0;
    HRESULT hr = IUIAutomationElement_FindAll(root, TreeScope_Children, c, &arr);

    ok(hr == S_OK && arr, "FindAll returned %#lx\n", hr);
    if (!arr)
        return -1;
    IUIAutomationElementArray_get_Length(arr, &n);
    for (i = 0; i < n; i++)
    {
        IUIAutomationElement *e = NULL;

        IUIAutomationElementArray_GetElement(arr, i, &e);
        for (j = 0; j < want_count; j++)
        {
            IUIAutomationElement *w = from_handle(want[j]);

            if (same(e, w))
                found++;
            if (w)
                IUIAutomationElement_Release(w);
        }
        if (e)
            IUIAutomationElement_Release(e);
    }
    IUIAutomationElementArray_Release(arr);
    /* returns the number of children found; the caller compares it with the length when that matters */
    return (found == n) ? n : -2 - (n - found);
}

typedef HRESULT (*create2_t)(IUIAutomationCondition *, IUIAutomationCondition *, IUIAutomationCondition **);

static HRESULT create_and(IUIAutomationCondition *a, IUIAutomationCondition *b, IUIAutomationCondition **o)
{
    return IUIAutomation_CreateAndCondition(ui, a, b, o);
}

static HRESULT create_or(IUIAutomationCondition *a, IUIAutomationCondition *b, IUIAutomationCondition **o)
{
    return IUIAutomation_CreateOrCondition(ui, a, b, o);
}

static SAFEARRAY *unk_array(IUIAutomationCondition **c, int n, LONG lb)
{
    SAFEARRAYBOUND b;
    SAFEARRAY *sa;
    int i;

    b.cElements = n;
    b.lLbound = lb;
    sa = SafeArrayCreate(VT_UNKNOWN, 1, &b);
    for (i = 0; i < n; i++)
    {
        LONG idx = lb + i;

        SafeArrayPutElement(sa, &idx, (IUnknown *)c[i]);
    }
    return sa;
}

static void test_children(BOOL is_and, IUIAutomationCondition *cond, IUIAutomationCondition **expect, int count, const char *what)
{
    IUIAutomationCondition **arr = (void *)0x1, **dummy;
    SAFEARRAY *sa = NULL;
    IUnknown *unk, *unk2;
    LONG lb = 77, ub = 77;
    VARTYPE vt = 0;
    int n = -1, i, cnt2 = -1;
    HRESULT hr;
    IUIAutomationAndCondition *ac = NULL;
    IUIAutomationOrCondition *oc = NULL;
    void *other = NULL;

    hr = IUIAutomationCondition_QueryInterface(cond, is_and ? &IID_IUIAutomationAndCondition : &IID_IUIAutomationOrCondition, (void **)(is_and ? (void **)&ac : (void **)&oc));
    ok(hr == S_OK, "%s: QueryInterface of the own interface returned %#lx\n", what, hr);
    if (hr != S_OK)
        return;
    hr = IUIAutomationCondition_QueryInterface(cond, is_and ? &IID_IUIAutomationOrCondition : &IID_IUIAutomationAndCondition, &other);
    ok(hr == E_NOINTERFACE && !other, "%s: QueryInterface of the other interface returned %#lx\n", what, hr);
    hr = IUIAutomationCondition_QueryInterface(cond, &IID_IUIAutomationNotCondition, &other);
    ok(hr == E_NOINTERFACE && !other, "%s: QueryInterface of Not returned %#lx\n", what, hr);
    hr = IUIAutomationCondition_QueryInterface(cond, &IID_IUIAutomationPropertyCondition, &other);
    ok(hr == E_NOINTERFACE && !other, "%s: QueryInterface of Property returned %#lx\n", what, hr);
    hr = IUIAutomationCondition_QueryInterface(cond, &IID_IUIAutomationBoolCondition, &other);
    ok(hr == E_NOINTERFACE && !other, "%s: QueryInterface of Bool returned %#lx\n", what, hr);

#define CALL(m, ...) (is_and ? IUIAutomationAndCondition_##m(ac, ##__VA_ARGS__) : IUIAutomationOrCondition_##m(oc, ##__VA_ARGS__))
    hr = CALL(get_ChildCount, &n);
    ok(hr == S_OK && n == count, "%s: ChildCount returned %#lx, %d (expected %d)\n", what, hr, n, count);
    hr = CALL(get_ChildCount, NULL);
    ok(hr == E_POINTER, "%s: ChildCount with no pointer returned %#lx\n", what, hr);

    hr = CALL(GetChildrenAsNativeArray, &arr, &cnt2);
    ok(hr == S_OK && cnt2 == count && arr, "%s: GetChildrenAsNativeArray returned %#lx, %d, %p\n", what, hr, cnt2, arr);
    if (hr == S_OK && arr)
    {
        for (i = 0; i < count && i < cnt2; i++)
        {
            IUIAutomationCondition_QueryInterface(arr[i], &IID_IUnknown, (void **)&unk);
            IUIAutomationCondition_QueryInterface(expect[i], &IID_IUnknown, (void **)&unk2);
            ok(unk == unk2, "%s: native child %d is another object\n", what, i);
            IUnknown_Release(unk);
            IUnknown_Release(unk2);
            IUIAutomationCondition_Release(arr[i]);
        }
        CoTaskMemFree(arr);
    }
    dummy = (void *)0x1;
    hr = CALL(GetChildrenAsNativeArray, NULL, &cnt2);
    ok(hr == E_POINTER, "%s: GetChildrenAsNativeArray with no array pointer returned %#lx\n", what, hr);
    hr = CALL(GetChildrenAsNativeArray, &dummy, NULL);
    ok(hr == E_POINTER, "%s: GetChildrenAsNativeArray with no count pointer returned %#lx\n", what, hr);

    hr = CALL(GetChildren, &sa);
    ok(hr == S_OK && sa, "%s: GetChildren returned %#lx\n", what, hr);
    if (sa)
    {
        ok(SafeArrayGetDim(sa) == 1, "%s: the array has %u dimensions\n", what, SafeArrayGetDim(sa));
        SafeArrayGetVartype(sa, &vt);
        ok(vt == VT_UNKNOWN, "%s: the array holds vartype %u\n", what, vt);
        SafeArrayGetLBound(sa, 1, &lb);
        SafeArrayGetUBound(sa, 1, &ub);
        ok(lb == 0 && ub == count - 1, "%s: the bounds are %ld..%ld\n", what, lb, ub);
        for (i = 0; i < count && ub == count - 1; i++)
        {
            LONG idx = i;

            unk = NULL;
            SafeArrayGetElement(sa, &idx, &unk);
            IUIAutomationCondition_QueryInterface(expect[i], &IID_IUnknown, (void **)&unk2);
            ok(unk == unk2, "%s: array child %d is another object\n", what, i);
            if (unk)
                IUnknown_Release(unk);
            IUnknown_Release(unk2);
        }
        SafeArrayDestroy(sa);
    }
    hr = CALL(GetChildren, NULL);
    ok(hr == E_POINTER, "%s: GetChildren with no pointer returned %#lx\n", what, hr);
#undef CALL
    if (ac)
        IUIAutomationAndCondition_Release(ac);
    if (oc)
        IUIAutomationOrCondition_Release(oc);
}

static void test_create(BOOL is_and)
{
    const char *kind = is_and ? "And" : "Or";
    create2_t create2 = is_and ? create_and : create_or;
    IUIAutomationCondition *p1 = name_cond(L"B1"), *p2 = name_cond(L"B2"), *p3 = name_cond(L"E1"), *c = NULL;
    IUIAutomationCondition *three[3] = { p1, p2, p3 }, *none[1] = { NULL }, *with_null[2] = { p1, NULL };
    IUIAutomationCondition *two[2] = { p1, p2 }, *one[1] = { p1 };
    SAFEARRAY *sa;
    char what[64];
    HRESULT hr;

    sprintf(what, "%s(p1,p2)", kind);
    hr = create2(p1, p2, &c);
    ok(hr == S_OK && c, "%s: returned %#lx\n", what, hr);
    if (c)
    {
        test_children(is_and, c, two, 2, what);
        IUIAutomationCondition_Release(c);
    }
    c = (void *)0x1;
    hr = create2(NULL, p1, &c);
    ok(hr == E_POINTER, "%s(NULL,p1) returned %#lx\n", kind, hr);
    hr = create2(p1, NULL, &c);
    ok(hr == E_POINTER, "%s(p1,NULL) returned %#lx\n", kind, hr);
    hr = create2(NULL, NULL, &c);
    ok(hr == E_POINTER, "%s(NULL,NULL) returned %#lx\n", kind, hr);
    hr = create2(p1, p2, NULL);
    ok(hr == E_POINTER, "%s with no result pointer returned %#lx\n", kind, hr);

#define NATIVE(a, n, o) (is_and ? IUIAutomation_CreateAndConditionFromNativeArray(ui, a, n, o) : IUIAutomation_CreateOrConditionFromNativeArray(ui, a, n, o))
#define FROMARRAY(s, o) (is_and ? IUIAutomation_CreateAndConditionFromArray(ui, s, o) : IUIAutomation_CreateOrConditionFromArray(ui, s, o))
    c = NULL;
    hr = NATIVE(three, 3, &c);
    sprintf(what, "%sFromNativeArray(3)", kind);
    ok(hr == S_OK && c, "%s returned %#lx\n", what, hr);
    if (c)
    {
        test_children(is_and, c, three, 3, what);
        IUIAutomationCondition_Release(c);
    }
    c = NULL;
    hr = NATIVE(three, 0, &c);
    sprintf(what, "%sFromNativeArray(0)", kind);
    ok(hr == S_OK && c, "%s returned %#lx\n", what, hr);
    if (c)
    {
        test_children(is_and, c, three, 0, what);
        IUIAutomationCondition_Release(c);
    }
    c = NULL;
    hr = NATIVE(one, 1, &c);
    sprintf(what, "%sFromNativeArray(1)", kind);
    ok(hr == S_OK && c, "%s returned %#lx\n", what, hr);
    if (c)
    {
        test_children(is_and, c, one, 1, what);
        IUIAutomationCondition_Release(c);
    }
    c = (void *)0x1;
    hr = NATIVE(three, -1, &c);
    ok(hr == E_INVALIDARG, "%sFromNativeArray(-1) returned %#lx\n", kind, hr);
    hr = NATIVE(NULL, 2, &c);
    ok(hr == E_POINTER, "%sFromNativeArray(NULL,2) returned %#lx\n", kind, hr);
    hr = NATIVE(NULL, 0, &c);
    ok(hr == E_POINTER, "%sFromNativeArray(NULL,0) returned %#lx\n", kind, hr);
    hr = NATIVE(with_null, 2, &c);
    ok(hr == E_POINTER, "%sFromNativeArray(with a NULL) returned %#lx\n", kind, hr);
    hr = NATIVE(none, 1, &c);
    ok(hr == E_POINTER, "%sFromNativeArray(only a NULL) returned %#lx\n", kind, hr);
    hr = NATIVE(three, 3, NULL);
    ok(hr == E_POINTER, "%sFromNativeArray with no result pointer returned %#lx\n", kind, hr);

    c = NULL;
    sa = unk_array(three, 3, 0);
    hr = FROMARRAY(sa, &c);
    sprintf(what, "%sFromArray(3)", kind);
    ok(hr == S_OK && c, "%s returned %#lx\n", what, hr);
    if (c)
    {
        test_children(is_and, c, three, 3, what);
        IUIAutomationCondition_Release(c);
    }
    SafeArrayDestroy(sa);
    c = NULL;
    sa = unk_array(two, 2, 5);
    hr = FROMARRAY(sa, &c);
    sprintf(what, "%sFromArray(lower bound 5)", kind);
    ok(hr == S_OK && c, "%s returned %#lx\n", what, hr);
    if (c)
    {
        test_children(is_and, c, two, 2, what);
        IUIAutomationCondition_Release(c);
    }
    SafeArrayDestroy(sa);
    c = NULL;
    sa = unk_array(three, 0, 0);
    hr = FROMARRAY(sa, &c);
    sprintf(what, "%sFromArray(0)", kind);
    ok(hr == S_OK && c, "%s returned %#lx\n", what, hr);
    if (c)
    {
        test_children(is_and, c, three, 0, what);
        IUIAutomationCondition_Release(c);
    }
    SafeArrayDestroy(sa);
    c = (void *)0x1;
    sa = SafeArrayCreateVector(VT_DISPATCH, 0, 3);
    hr = FROMARRAY(sa, &c);
    ok(hr == E_INVALIDARG, "%sFromArray(VT_DISPATCH) returned %#lx\n", kind, hr);
    SafeArrayDestroy(sa);
    sa = SafeArrayCreateVector(VT_I4, 0, 3);
    hr = FROMARRAY(sa, &c);
    ok(hr == E_INVALIDARG, "%sFromArray(VT_I4) returned %#lx\n", kind, hr);
    SafeArrayDestroy(sa);
    hr = FROMARRAY(NULL, &c);
    ok(hr == E_POINTER, "%sFromArray(NULL) returned %#lx\n", kind, hr);
    {
        SAFEARRAYBOUND b[2] = { { 2, 0 }, { 2, 0 } };

        sa = SafeArrayCreate(VT_UNKNOWN, 2, b);
        hr = FROMARRAY(sa, &c);
        ok(hr == E_INVALIDARG, "%sFromArray(2 dimensions) returned %#lx\n", kind, hr);
        SafeArrayDestroy(sa);
    }
    sa = unk_array(with_null, 2, 0);
    hr = FROMARRAY(sa, &c);
    ok(hr == E_INVALIDARG, "%sFromArray(second element NULL) returned %#lx\n", kind, hr);
    SafeArrayDestroy(sa);
    {
        IUIAutomationElement *e = from_handle(g_top);
        SAFEARRAY *sa2 = SafeArrayCreateVector(VT_UNKNOWN, 0, 2);
        LONG i = 0;

        SafeArrayPutElement(sa2, &i, (IUnknown *)p1);
        i = 1;
        SafeArrayPutElement(sa2, &i, (IUnknown *)e);
        hr = FROMARRAY(sa2, &c);
        ok(hr == E_INVALIDARG, "%sFromArray(an element) returned %#lx\n", kind, hr);
        SafeArrayDestroy(sa2);
        if (e)
            IUIAutomationElement_Release(e);
    }
    hr = FROMARRAY(NULL, NULL);
    ok(hr == E_POINTER, "%sFromArray with nothing returned %#lx\n", kind, hr);
#undef NATIVE
#undef FROMARRAY

    IUIAutomationCondition_Release(p3);
    IUIAutomationCondition_Release(p2);
    IUIAutomationCondition_Release(p1);
}

static void test_find(void)
{
    IUIAutomationElement *top = from_handle(g_top);
    IUIAutomationCondition *p1 = name_cond(L"B1"), *p2 = name_cond(L"B2"), *t = NULL, *c = NULL;
    IUIAutomationElementArray *arr = NULL, *arr_all = NULL;
    HWND h1[1] = { g_b1 }, h12[2] = { g_b1, g_b2 };
    int n_all = -1, n = -1;
    HRESULT hr;

    IUIAutomation_CreateTrueCondition(ui, &t);
    hr = IUIAutomationElement_FindAll(top, TreeScope_Children, t, &arr_all);
    ok(hr == S_OK && arr_all, "FindAll(true) returned %#lx\n", hr);
    if (arr_all)
        IUIAutomationElementArray_get_Length(arr_all, &n_all);

    hr = IUIAutomation_CreateAndCondition(ui, p1, p2, &c);
    ok(hr == S_OK, "CreateAndCondition returned %#lx\n", hr);
    ok(count_children(top, c, h1, 0) == 0, "And(B1,B2) matches a child\n");
    IUIAutomationCondition_Release(c);
    hr = IUIAutomation_CreateOrCondition(ui, p1, p2, &c);
    ok(hr == S_OK, "CreateOrCondition returned %#lx\n", hr);
    ok(count_children(top, c, h12, 2) == 2, "Or(B1,B2) does not match the two buttons\n");
    IUIAutomationCondition_Release(c);
    hr = IUIAutomation_CreateAndCondition(ui, t, p1, &c);
    ok(hr == S_OK, "CreateAndCondition returned %#lx\n", hr);
    ok(count_children(top, c, h1, 1) == 1, "And(true,B1) does not match only B1\n");
    IUIAutomationCondition_Release(c);

    hr = IUIAutomation_CreateAndConditionFromNativeArray(ui, &p1, 0, &c);
    ok(hr == S_OK && c, "And() returned %#lx\n", hr);
    hr = IUIAutomationElement_FindAll(top, TreeScope_Children, c, &arr);
    ok(hr == S_OK && arr, "FindAll(And()) returned %#lx\n", hr);
    if (arr)
    {
        IUIAutomationElementArray_get_Length(arr, &n);
        ok(n == n_all, "And() matches %d children, the true condition %d\n", n, n_all);
        IUIAutomationElementArray_Release(arr);
    }
    IUIAutomationCondition_Release(c);
    arr = NULL;
    hr = IUIAutomation_CreateOrConditionFromNativeArray(ui, &p1, 0, &c);
    ok(hr == S_OK && c, "Or() returned %#lx\n", hr);
    hr = IUIAutomationElement_FindAll(top, TreeScope_Children, c, &arr);
    ok(hr == S_OK && arr, "FindAll(Or()) returned %#lx\n", hr);
    if (arr)
    {
        n = -1;
        IUIAutomationElementArray_get_Length(arr, &n);
        ok(n == 0, "Or() matches %d children\n", n);
        IUIAutomationElementArray_Release(arr);
    }
    IUIAutomationCondition_Release(c);

    if (arr_all)
        IUIAutomationElementArray_Release(arr_all);
    IUIAutomationCondition_Release(t);
    IUIAutomationCondition_Release(p2);
    IUIAutomationCondition_Release(p1);
    if (top)
        IUIAutomationElement_Release(top);
}

static IUIAutomationCondition *control_type_cond(int type)
{
    IUIAutomationCondition *c = NULL;
    VARIANT v;

    VariantInit(&v);
    V_VT(&v) = VT_I4;
    V_I4(&v) = type;
    IUIAutomation_CreatePropertyCondition(ui, UIA_ControlTypePropertyId, v, &c);
    return c;
}

static void test_normalize(void)
{
    IUIAutomationElement *b1 = from_handle(g_b1), *top = from_handle(g_top), *out = (void *)0x1, *w;
    IUIAutomationTreeWalker *walker = NULL;
    IUIAutomationCacheRequest *req = NULL;
    IUIAutomationCondition *p1 = name_cond(L"B1"), *win = control_type_cond(UIA_WindowControlTypeId), *f = NULL;
    HRESULT hr;

    /* the control view walker: the element itself */
    hr = IUIAutomation_get_ControlViewWalker(ui, &walker);
    ok(hr == S_OK && walker, "get_ControlViewWalker returned %#lx\n", hr);
    out = NULL;
    hr = IUIAutomationTreeWalker_NormalizeElement(walker, b1, &out);
    ok(hr == S_OK && out, "NormalizeElement (control view) returned %#lx\n", hr);
    ok(same(out, b1), "NormalizeElement (control view) returned another element\n");
    if (out)
        IUIAutomationElement_Release(out);
    out = (void *)0x1;
    hr = IUIAutomationTreeWalker_NormalizeElement(walker, NULL, &out);
    ok(hr == E_POINTER, "NormalizeElement of NULL returned %#lx\n", hr);
    hr = IUIAutomationTreeWalker_NormalizeElement(walker, b1, NULL);
    ok(hr == E_POINTER, "NormalizeElement with no result pointer returned %#lx\n", hr);
    IUIAutomationTreeWalker_Release(walker);

    /* a walker that matches only the button B1 */
    IUIAutomation_CreateTreeWalker(ui, p1, &walker);
    out = NULL;
    hr = IUIAutomationTreeWalker_NormalizeElement(walker, b1, &out);
    ok(hr == S_OK && out, "NormalizeElement (B1 walker, B1) returned %#lx\n", hr);
    ok(same(out, b1), "NormalizeElement (B1 walker, B1) returned another element\n");
    if (out)
        IUIAutomationElement_Release(out);
    out = (void *)0x1;
    hr = IUIAutomationTreeWalker_NormalizeElement(walker, top, &out);
    ok(hr == UIA_E_ELEMENTNOTAVAILABLE, "NormalizeElement (B1 walker, window) returned %#lx\n", hr);
    ok(!out, "NormalizeElement (B1 walker, window) returned an element\n");
    IUIAutomationTreeWalker_Release(walker);

    /* a walker for windows: the window of a button */
    IUIAutomation_CreateTreeWalker(ui, win, &walker);
    out = NULL;
    hr = IUIAutomationTreeWalker_NormalizeElement(walker, b1, &out);
    ok(hr == S_OK && out, "NormalizeElement (window walker, button) returned %#lx\n", hr);
    ok(same(out, top), "NormalizeElement (window walker, button) did not return the window\n");
    if (out)
        IUIAutomationElement_Release(out);
    out = NULL;
    hr = IUIAutomationTreeWalker_NormalizeElement(walker, top, &out);
    ok(hr == S_OK && out, "NormalizeElement (window walker, window) returned %#lx\n", hr);
    ok(same(out, top), "NormalizeElement (window walker, window) returned another element\n");
    if (out)
        IUIAutomationElement_Release(out);

    /* with a cache request */
    IUIAutomation_CreateCacheRequest(ui, &req);
    IUIAutomationCacheRequest_AddProperty(req, UIA_ProcessIdPropertyId);
    out = NULL;
    hr = IUIAutomationTreeWalker_NormalizeElementBuildCache(walker, b1, req, &out);
    ok(hr == S_OK && out, "NormalizeElementBuildCache returned %#lx\n", hr);
    ok(same(out, top), "NormalizeElementBuildCache did not return the window\n");
    if (out)
        IUIAutomationElement_Release(out);
    out = (void *)0x1;
    hr = IUIAutomationTreeWalker_NormalizeElementBuildCache(walker, b1, NULL, &out);
    ok(hr == E_POINTER, "NormalizeElementBuildCache with no request returned %#lx\n", hr);
    hr = IUIAutomationTreeWalker_NormalizeElementBuildCache(walker, NULL, req, &out);
    ok(hr == E_POINTER, "NormalizeElementBuildCache of NULL returned %#lx\n", hr);
    hr = IUIAutomationTreeWalker_NormalizeElementBuildCache(walker, b1, req, NULL);
    ok(hr == E_POINTER, "NormalizeElementBuildCache with no result pointer returned %#lx\n", hr);
    IUIAutomationCacheRequest_Release(req);
    IUIAutomationTreeWalker_Release(walker);

    /* a walker that matches nothing */
    IUIAutomation_CreateFalseCondition(ui, &f);
    IUIAutomation_CreateTreeWalker(ui, f, &walker);
    out = (void *)0x1;
    hr = IUIAutomationTreeWalker_NormalizeElement(walker, b1, &out);
    ok(hr == UIA_E_ELEMENTNOTAVAILABLE, "NormalizeElement (false walker) returned %#lx\n", hr);
    ok(!out, "NormalizeElement (false walker) returned an element\n");
    IUIAutomationTreeWalker_Release(walker);
    IUIAutomationCondition_Release(f);
    (void)w;

    IUIAutomationCondition_Release(win);
    IUIAutomationCondition_Release(p1);
    if (top)
        IUIAutomationElement_Release(top);
    if (b1)
        IUIAutomationElement_Release(b1);
}

static void test_build_cache(void)
{
    IUIAutomationElement *root = NULL, *r2 = NULL, *e = (void *)0x1, *top = from_handle(g_top);
    IUIAutomationCacheRequest *req = NULL;
    HRESULT hr;
    BSTR name = NULL;

    IUIAutomation_CreateCacheRequest(ui, &req);
    IUIAutomationCacheRequest_AddProperty(req, UIA_NamePropertyId);

    hr = IUIAutomation_GetRootElementBuildCache(ui, req, &root);
    ok(hr == S_OK && root, "GetRootElementBuildCache returned %#lx\n", hr);
    hr = IUIAutomation_GetRootElement(ui, &r2);
    ok(hr == S_OK && r2, "GetRootElement returned %#lx\n", hr);
    ok(same(root, r2), "GetRootElementBuildCache returned another element than GetRootElement\n");
    if (root)
        IUIAutomationElement_Release(root);
    if (r2)
        IUIAutomationElement_Release(r2);
    hr = IUIAutomation_GetRootElementBuildCache(ui, NULL, &e);
    ok(hr == E_POINTER, "GetRootElementBuildCache with no request returned %#lx\n", hr);
    ok(!e, "GetRootElementBuildCache with no request returned an element\n");
    hr = IUIAutomation_GetRootElementBuildCache(ui, req, NULL);
    ok(hr == E_POINTER, "GetRootElementBuildCache with no result pointer returned %#lx\n", hr);

    e = NULL;
    hr = IUIAutomation_ElementFromHandleBuildCache(ui, (UIA_HWND)g_top, req, &e);
    ok(hr == S_OK && e, "ElementFromHandleBuildCache returned %#lx\n", hr);
    ok(same(e, top), "ElementFromHandleBuildCache returned another element than ElementFromHandle\n");
    if (e)
    {
        IUIAutomationElement_Release(e);
        e = NULL;
    }
    e = (void *)0x1;
    hr = IUIAutomation_ElementFromHandleBuildCache(ui, NULL, req, &e);
    ok(hr == UIA_E_ELEMENTNOTAVAILABLE, "ElementFromHandleBuildCache(NULL) returned %#lx\n", hr);
    ok(!e, "ElementFromHandleBuildCache(NULL) returned an element\n");
    e = (void *)0x1;
    hr = IUIAutomation_ElementFromHandleBuildCache(ui, (UIA_HWND)(INT_PTR)0x1234, req, &e);
    ok(hr == UIA_E_ELEMENTNOTAVAILABLE, "ElementFromHandleBuildCache(bad handle) returned %#lx\n", hr);
    hr = IUIAutomation_ElementFromHandleBuildCache(ui, (UIA_HWND)g_top, NULL, &e);
    ok(hr == E_POINTER, "ElementFromHandleBuildCache with no request returned %#lx\n", hr);
    hr = IUIAutomation_ElementFromHandleBuildCache(ui, (UIA_HWND)g_top, req, NULL);
    ok(hr == E_POINTER, "ElementFromHandleBuildCache with no result pointer returned %#lx\n", hr);
    (void)name;

    IUIAutomationCacheRequest_Release(req);
    if (top)
        IUIAutomationElement_Release(top);
}

START_TEST(UiaFindConditions)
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
    Sleep(300);

    test_create(TRUE);
    test_create(FALSE);
    test_find();
    test_normalize();
    test_build_cache();

    IUIAutomation_Release(ui);
    SetEvent(g_quit);
    WaitForSingleObject(thread, 10000);
    CoUninitialize();
}
