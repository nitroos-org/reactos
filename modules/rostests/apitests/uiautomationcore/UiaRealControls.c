/*
 * PROJECT:     NitroOS
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     A UI Automation client presses a real push button, toggles real check boxes, selects a real
 *              radio button and sets the text of a real edit of a test window
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expected results were measured on Windows 10 22H2 (build 19045) with the same calls: push button = control
 * type Button with the Invoke pattern, Invoke raises BN_CLICKED once; check box = CheckBox with the Toggle pattern,
 * Toggle flips the check state; 3-state box cycles unchecked, checked, indeterminate; radio button = RadioButton
 * with the SelectionItem pattern, Select checks it and unchecks the other of the group; edit = Edit with the Value
 * pattern, SetValue changes the text; Invoke on a disabled button fails with UIA_E_ELEMENTNOTENABLED and clicks nothing.
 * The default action string is not tested.
 */

#include <apitest.h>
#include <ole2.h>
#include <oleauto.h>
#include <uiautomation.h>

enum { ID_PUSH = 1, ID_CHECK, ID_RADIO1, ID_RADIO2, ID_EDIT, ID_DISABLED, ID_TRI, ID_LAST };

static HWND g_wnd, g_c[ID_LAST];
static volatile LONG g_clicks[ID_LAST];
static HANDLE g_ready;

typedef HRESULT (WINAPI *PFN_Node)(HWND, HUIANODE *);
typedef HRESULT (WINAPI *PFN_Prop)(HUIANODE, PROPERTYID, VARIANT *);
typedef HRESULT (WINAPI *PFN_Pat)(HUIANODE, PATTERNID, HUIAPATTERNOBJECT *);
typedef BOOL (WINAPI *PFN_Rel)(HUIAPATTERNOBJECT);
typedef BOOL (WINAPI *PFN_NodeRel)(HUIANODE);
typedef HRESULT (WINAPI *PFN_Call)(HUIAPATTERNOBJECT);
typedef HRESULT (WINAPI *PFN_SetV)(HUIAPATTERNOBJECT, LPCWSTR);
static PFN_Node pNode;
static PFN_Prop pProp;
static PFN_Pat pPat;
static PFN_Rel pRel;
static PFN_NodeRel pNodeRel;
static PFN_Call pInvoke, pToggle, pSelect;
static PFN_SetV pSetValue;

static LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    if (m == WM_COMMAND && HIWORD(wp) == BN_CLICKED && LOWORD(wp) < ID_LAST)
        InterlockedIncrement(&g_clicks[LOWORD(wp)]);
    if (m == WM_CLOSE)
    {
        DestroyWindow(w);
        return 0;
    }
    if (m == WM_DESTROY)
    {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

static DWORD WINAPI WindowThread(LPVOID p)
{
    WNDCLASSW wc;
    MSG msg;
    HINSTANCE h = GetModuleHandleW(NULL);

    ZeroMemory(&wc, sizeof(wc));
    wc.lpfnWndProc = WndProc;
    wc.hInstance = h;
    wc.lpszClassName = L"UiaRealControls";
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    RegisterClassW(&wc);
    g_wnd = CreateWindowW(wc.lpszClassName, L"UiaRealControls", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 50, 50, 420, 320, NULL, NULL, h, NULL);
    g_c[ID_PUSH] = CreateWindowW(L"Button", L"&Press", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON, 10, 10, 100, 26, g_wnd, (HMENU)(INT_PTR)ID_PUSH, h, NULL);
    g_c[ID_CHECK] = CreateWindowW(L"Button", L"Check", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 10, 46, 100, 26, g_wnd, (HMENU)(INT_PTR)ID_CHECK, h, NULL);
    g_c[ID_RADIO1] = CreateWindowW(L"Button", L"One", WS_CHILD | WS_VISIBLE | WS_GROUP | WS_TABSTOP | BS_AUTORADIOBUTTON, 10, 82, 100, 26, g_wnd, (HMENU)(INT_PTR)ID_RADIO1, h, NULL);
    g_c[ID_RADIO2] = CreateWindowW(L"Button", L"Two", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON, 10, 118, 100, 26, g_wnd, (HMENU)(INT_PTR)ID_RADIO2, h, NULL);
    g_c[ID_EDIT] = CreateWindowW(L"Edit", L"initial", WS_CHILD | WS_VISIBLE | WS_BORDER | WS_TABSTOP, 130, 10, 200, 24, g_wnd, (HMENU)(INT_PTR)ID_EDIT, h, NULL);
    g_c[ID_DISABLED] = CreateWindowW(L"Button", L"Off", WS_CHILD | WS_VISIBLE | WS_DISABLED | BS_PUSHBUTTON, 130, 46, 100, 26, g_wnd, (HMENU)(INT_PTR)ID_DISABLED, h, NULL);
    g_c[ID_TRI] = CreateWindowW(L"Button", L"Tri", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTO3STATE, 130, 82, 100, 26, g_wnd, (HMENU)(INT_PTR)ID_TRI, h, NULL);
    SetEvent(g_ready);
    while (GetMessageW(&msg, NULL, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}

static int GetAvailable(HUIANODE n, PROPERTYID id)
{
    VARIANT v;

    VariantInit(&v);
    if (FAILED(pProp(n, id, &v)) || V_VT(&v) != VT_BOOL)
        return 0;
    return V_BOOL(&v) != VARIANT_FALSE;
}

static int GetControlType(HUIANODE n)
{
    VARIANT v;

    VariantInit(&v);
    if (FAILED(pProp(n, UIA_ControlTypePropertyId, &v)) || V_VT(&v) != VT_I4)
        return -1;
    return V_I4(&v);
}

static void check_row(const char *name, int id, int type, PROPERTYID avail)
{
    HUIANODE n = NULL;
    HRESULT hr = pNode(g_c[id], &n);

    ok(hr == S_OK, "%s: UiaNodeFromHandle returned %#lx\n", name, hr);
    if (hr != S_OK)
        return;
    ok(GetControlType(n) == type, "%s: control type %d, expected %d\n", name, GetControlType(n), type);
    ok(GetAvailable(n, avail) == 1, "%s: the pattern is not offered\n", name);
    pNodeRel(n);
}

static HRESULT do_action(int id, PATTERNID pattern, int which, LPCWSTR text)
{
    HUIANODE n = NULL;
    HUIAPATTERNOBJECT po = NULL;
    HRESULT hr = pNode(g_c[id], &n), hr2;

    if (FAILED(hr))
        return hr;
    hr = pPat(n, pattern, &po);
    if (FAILED(hr) || !po)
    {
        pNodeRel(n);
        return FAILED(hr) ? hr : E_FAIL;
    }
    hr2 = which == 0 ? pInvoke(po) : which == 1 ? pToggle(po) : which == 2 ? pSelect(po) : pSetValue(po, text);
    pRel(po);
    pNodeRel(n);
    return hr2;
}

/* the action may complete a moment after the call returns */
static BOOL wait_check(int id, int expected)
{
    int i;

    for (i = 0; i < 40; i++)
    {
        if ((int)SendMessageW(g_c[id], BM_GETCHECK, 0, 0) == expected)
            return TRUE;
        Sleep(50);
    }
    return FALSE;
}

static void test_push(void)
{
    HRESULT hr;
    int i;

    check_row("push button", ID_PUSH, UIA_ButtonControlTypeId, UIA_IsInvokePatternAvailablePropertyId);
    hr = do_action(ID_PUSH, UIA_InvokePatternId, 0, NULL);
    ok(hr == S_OK, "Invoke on the push button returned %#lx\n", hr);
    for (i = 0; i < 40 && g_clicks[ID_PUSH] == 0; i++)
        Sleep(50);
    ok(g_clicks[ID_PUSH] == 1, "the push button was clicked %ld times, expected 1\n", g_clicks[ID_PUSH]);

    hr = do_action(ID_DISABLED, UIA_InvokePatternId, 0, NULL);
    ok(hr == UIA_E_ELEMENTNOTENABLED, "Invoke on the disabled button returned %#lx\n", hr);
    Sleep(200);
    ok(g_clicks[ID_DISABLED] == 0, "the disabled button was clicked %ld times\n", g_clicks[ID_DISABLED]);
}

static void test_toggle(void)
{
    HRESULT hr;

    check_row("check box", ID_CHECK, UIA_CheckBoxControlTypeId, UIA_IsTogglePatternAvailablePropertyId);
    hr = do_action(ID_CHECK, UIA_TogglePatternId, 1, NULL);
    ok(hr == S_OK, "Toggle on the check box returned %#lx\n", hr);
    ok(wait_check(ID_CHECK, BST_CHECKED), "the check box is not checked after the first Toggle\n");
    hr = do_action(ID_CHECK, UIA_TogglePatternId, 1, NULL);
    ok(hr == S_OK, "second Toggle on the check box returned %#lx\n", hr);
    ok(wait_check(ID_CHECK, BST_UNCHECKED), "the check box is not unchecked after the second Toggle\n");

    check_row("3-state box", ID_TRI, UIA_CheckBoxControlTypeId, UIA_IsTogglePatternAvailablePropertyId);
    do_action(ID_TRI, UIA_TogglePatternId, 1, NULL);
    ok(wait_check(ID_TRI, BST_CHECKED), "3-state box: first Toggle did not check it\n");
    do_action(ID_TRI, UIA_TogglePatternId, 1, NULL);
    ok(wait_check(ID_TRI, BST_INDETERMINATE), "3-state box: second Toggle did not make it indeterminate\n");
    do_action(ID_TRI, UIA_TogglePatternId, 1, NULL);
    ok(wait_check(ID_TRI, BST_UNCHECKED), "3-state box: third Toggle did not uncheck it\n");
}

static void test_select(void)
{
    HRESULT hr;

    check_row("radio button 1", ID_RADIO1, UIA_RadioButtonControlTypeId, UIA_IsSelectionItemPatternAvailablePropertyId);
    check_row("radio button 2", ID_RADIO2, UIA_RadioButtonControlTypeId, UIA_IsSelectionItemPatternAvailablePropertyId);
    ok((int)SendMessageW(g_c[ID_RADIO1], BM_GETCHECK, 0, 0) == BST_UNCHECKED, "radio 1 starts checked\n");
    hr = do_action(ID_RADIO2, UIA_SelectionItemPatternId, 2, NULL);
    ok(hr == S_OK, "Select on radio 2 returned %#lx\n", hr);
    ok(wait_check(ID_RADIO2, BST_CHECKED), "radio 2 is not checked after Select\n");
    ok((int)SendMessageW(g_c[ID_RADIO1], BM_GETCHECK, 0, 0) == BST_UNCHECKED, "radio 1 got checked by selecting radio 2\n");
    hr = do_action(ID_RADIO1, UIA_SelectionItemPatternId, 2, NULL);
    ok(hr == S_OK, "Select on radio 1 returned %#lx\n", hr);
    ok(wait_check(ID_RADIO1, BST_CHECKED), "radio 1 is not checked after Select\n");
    ok(wait_check(ID_RADIO2, BST_UNCHECKED), "radio 2 stays checked after selecting radio 1\n");
}

static void test_edit(void)
{
    WCHAR buf[64] = L"";
    HRESULT hr;
    int i;

    check_row("edit", ID_EDIT, UIA_EditControlTypeId, UIA_IsValuePatternAvailablePropertyId);
    hr = do_action(ID_EDIT, UIA_ValuePatternId, 3, L"hello uia");
    ok(hr == S_OK, "SetValue on the edit returned %#lx\n", hr);
    for (i = 0; i < 40; i++)
    {
        GetWindowTextW(g_c[ID_EDIT], buf, ARRAYSIZE(buf));
        if (!wcscmp(buf, L"hello uia"))
            break;
        Sleep(50);
    }
    ok(!wcscmp(buf, L"hello uia"), "the edit text is %ls\n", buf);
}

START_TEST(UiaRealControls)
{
    HMODULE m = LoadLibraryW(L"uiautomationcore.dll");
    HANDLE thread;

    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    pNode = (PFN_Node)GetProcAddress(m, "UiaNodeFromHandle");
    pProp = (PFN_Prop)GetProcAddress(m, "UiaGetPropertyValue");
    pPat = (PFN_Pat)GetProcAddress(m, "UiaGetPatternProvider");
    pRel = (PFN_Rel)GetProcAddress(m, "UiaPatternRelease");
    pNodeRel = (PFN_NodeRel)GetProcAddress(m, "UiaNodeRelease");
    pInvoke = (PFN_Call)GetProcAddress(m, "InvokePattern_Invoke");
    pToggle = (PFN_Call)GetProcAddress(m, "TogglePattern_Toggle");
    pSelect = (PFN_Call)GetProcAddress(m, "SelectionItemPattern_Select");
    pSetValue = (PFN_SetV)GetProcAddress(m, "ValuePattern_SetValue");
    if (!pNode || !pProp || !pPat || !pRel || !pNodeRel || !pInvoke || !pToggle || !pSelect || !pSetValue)
    {
        skip("the pattern functions are not exported\n");
        return;
    }
    g_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    thread = CreateThread(NULL, 0, WindowThread, NULL, 0, NULL);
    WaitForSingleObject(g_ready, 10000);
    Sleep(500);
    ok(g_wnd != NULL, "the test window was not created\n");
    if (g_wnd)
    {
        test_push();
        test_toggle();
        test_select();
        test_edit();
        PostMessageW(g_wnd, WM_CLOSE, 0, 0);
    }
    WaitForSingleObject(thread, 5000);
    CloseHandle(thread);
    CoUninitialize();
}
