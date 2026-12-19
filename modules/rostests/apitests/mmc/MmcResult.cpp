/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests of the result pane of the console host
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <objbase.h>
#include <ocidl.h>
#include <commctrl.h>
#include <mmc.h>

#include "hostpch.h"
#include "MmcHostSnapin.h"
#include "MmcTestOcx.h"

static const WCHAR g_SnapInsKey[] = L"SOFTWARE\\Microsoft\\MMC\\SnapIns\\";

typedef HRESULT (WINAPI *PFN_AtlAxCreateControlEx)(LPCOLESTR, HWND, IStream *, IUnknown **, IUnknown **, REFIID, IUnknown *);
typedef BOOL (WINAPI *PFN_AtlAxWinInit)(void);

/*
 * The container that hosts an ActiveX control in the result pane is the one of atl.dll. This test shows that it hosts
 * a trivial windowed control: the control is created, its window is a child of the window the host gave, it follows
 * the size of that window, and the host gets the control's own interface back.
 */
static void
test_ocx_container(void)
{
    HMODULE hAtl = LoadLibraryW(L"atl.dll");
    PFN_AtlAxCreateControlEx pCreate;
    PFN_AtlAxWinInit pInit;
    DWORD dwCookie;
    HWND hFrame, hHost, hControl;
    IUnknown *pContainer = NULL, *pControl = NULL;
    IHostTestOcx *pOcx = NULL;
    WCHAR Id[64];
    HRESULT hr;
    RECT rc;
    WNDCLASSW wc = { 0 };

    ok(hAtl != NULL, "atl.dll did not load (%lu)\n", GetLastError());
    if (!hAtl)
        return;
    pCreate = (PFN_AtlAxCreateControlEx)GetProcAddress(hAtl, "AtlAxCreateControlEx");
    pInit = (PFN_AtlAxWinInit)GetProcAddress(hAtl, "AtlAxWinInit");
    ok(pCreate != NULL && pInit != NULL, "atl.dll lacks AtlAxCreateControlEx or AtlAxWinInit\n");
    if (!pCreate || !pInit)
        return;

    ok(RegisterHostTestOcx(&dwCookie), "the test control did not register\n");
    ok(pInit() != FALSE, "AtlAxWinInit failed\n");

    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MmcResultTestFrame";
    RegisterClassW(&wc);
    hFrame = CreateWindowW(L"MmcResultTestFrame", L"", WS_OVERLAPPEDWINDOW, 0, 0, 400, 300, NULL, NULL, wc.hInstance, NULL);
    hHost = CreateWindowW(L"MmcResultTestFrame", L"", WS_CHILD | WS_VISIBLE, 10, 10, 200, 100, hFrame, NULL, wc.hInstance, NULL);
    ok(hFrame && hHost, "the windows were not created\n");

    StringFromGUID2(CLSID_HostTestOcx, Id, ARRAYSIZE(Id));
    hr = pCreate(Id, hHost, NULL, &pContainer, &pControl, IID_NULL, NULL);
    ok(hr == S_OK, "AtlAxCreateControlEx returned 0x%lx\n", hr);
    ok(pControl != NULL, "no control returned\n");
    ok(pContainer != NULL, "no container returned\n");
    if (!pControl)
        goto done;

    hr = pControl->QueryInterface(IID_IHostTestOcx, (void **)&pOcx);
    ok(hr == S_OK && pOcx != NULL, "the control does not answer its private interface: 0x%lx\n", hr);
    if (!pOcx)
        goto done;

    hControl = pOcx->GetControlWindow();
    ok(hControl != NULL, "the control has no window after creation\n");
    if (hControl)
    {
        ok(GetParent(hControl) == hHost, "the control window is not a child of the host window\n");
        GetClientRect(hControl, &rc);
        ok(rc.right == 200 && rc.bottom == 100, "the control is %ldx%ld, the host window is 200x100\n", rc.right, rc.bottom);

        MoveWindow(hHost, 10, 10, 300, 150, TRUE);
        GetClientRect(hControl, &rc);
        ok(rc.right == 300 && rc.bottom == 150, "after resizing the control is %ldx%ld, expected 300x150\n", rc.right, rc.bottom);
        ok(pOcx->GetRectCount() >= 1, "the control was never given a rectangle\n");
    }

done:
    if (pOcx)
        pOcx->Release();
    if (pControl)
        pControl->Release();
    if (pContainer)
        pContainer->Release();
    if (hFrame)
        DestroyWindow(hFrame);
    RevokeHostTestOcx(&dwCookie);
    UnregisterClassW(L"MmcResultTestFrame", wc.hInstance);
}


static BOOL
register_snapin_key(const CLSID &Clsid)
{
    WCHAR szGuid[64], szPath[200];
    HKEY hKey;

    StringFromGUID2(Clsid, szGuid, _countof(szGuid));
    wcscpy(szPath, g_SnapInsKey);
    wcscat(szPath, szGuid);
    wcscat(szPath, L"\\StandAlone");
    if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, szPath, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

static void
unregister_snapin_key(const CLSID &Clsid)
{
    WCHAR szGuid[64], szPath[200];
    HKEY hKey;

    StringFromGUID2(Clsid, szGuid, _countof(szGuid));
    wcscpy(szPath, g_SnapInsKey);
    wcscat(szPath, szGuid);
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szPath, 0, KEY_ALL_ACCESS, &hKey) == ERROR_SUCCESS)
    {
        RegDeleteKeyW(hKey, L"StandAlone");
        RegCloseKey(hKey);
    }
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, szPath);
}

/* The console program as these tests play it */
class CResultTestHost : public IScopeHost, public IResultHost
{
public:
    LONG_PTR Selected;
    int Updates;
    CResultTestHost() : Selected(0), Updates(0) { }
    virtual HRESULT UpdateAllViews(IDataObject *, LPARAM, LONG_PTR) { Updates++; return S_OK; }
    virtual void SelectScopeNode(LONG_PTR Handle) { Selected = Handle; }
};

/* One view as the console builds it: a window with a list view, one tree with the snap-in and its static node */
struct RESULT_SETUP
{
    CResultTestHost Host;
    CScopeTree Tree;
    CSnapinInstance *pInstance;
    CScopeNode *pRoot;
    LONG_PTR RootHandle;
    HWND hFrame, hList;
    CResultPane *pPane;

    RESULT_SETUP() : Tree(&Host), pInstance(NULL), pRoot(NULL), RootHandle(0), hFrame(NULL), hList(NULL), pPane(NULL) { }

    ~RESULT_SETUP()
    {
        delete pPane;
        delete pInstance;
        if (hFrame)
            DestroyWindow(hFrame);
    }

    BOOL Create(int Mode)
    {
        ResetHostTest();
        g_Test.ResultMode = Mode;

        hFrame = CreateWindowW(L"MmcResultTestFrame", L"", WS_OVERLAPPEDWINDOW, 0, 0, 500, 400, NULL, NULL,
                               GetModuleHandleW(NULL), NULL);
        hList = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | WS_VISIBLE | LVS_REPORT | LVS_SHAREIMAGELISTS, 0, 0, 300, 200,
                                hFrame, NULL, GetModuleHandleW(NULL), NULL);
        if (!hFrame || !hList)
            return FALSE;

        if (FAILED(CSnapinInstance::Create(CLSID_HostTestSnapin, &Tree, &pInstance)))
            return FALSE;
        if (FAILED(Tree.CreateStaticNode(pInstance, NULL, L"Root", 0, 0, &pRoot)))
            return FALSE;
        RootHandle = pRoot->Handle;
        pInstance->SetStaticNode(RootHandle);
        if (FAILED(pInstance->Initialize()))
            return FALSE;

        pPane = new CResultPane(&Tree, &Host);
        if (!pPane->Attach(hList, hFrame, L"Default"))
            return FALSE;
        RECT rc = { 0, 0, 300, 200 };
        pPane->SetRect(&rc);
        return TRUE;
    }

    int Columns() { return Header_GetItemCount(ListView_GetHeader(hList)); }

    /* the handle of the item at a list position */
    LONG_PTR HandleAt(int Index)
    {
        LVITEMW Lv;
        memset(&Lv, 0, sizeof(Lv));
        Lv.mask = LVIF_PARAM;
        Lv.iItem = Index;
        if (!SendMessageW(hList, LVM_GETITEMW, 0, (LPARAM)&Lv))
            return 0;
        return (LONG_PTR)Lv.lParam;
    }

    CStringW TextAt(int Index, int Col)
    {
        CAtlStringW Text;
        pPane->GetItemText(HandleAt(Index), Col, Text);
        return Text;
    }

    /* what the list view does when the user selects an item: the notification reaches the pane */
    void Select(int Index, BOOL bSelect)
    {
        NMLISTVIEW Nm;
        memset(&Nm, 0, sizeof(Nm));
        Nm.hdr.hwndFrom = hList;
        Nm.hdr.idFrom = 0;
        Nm.hdr.code = LVN_ITEMCHANGED;
        Nm.iItem = Index;
        Nm.uChanged = LVIF_STATE;
        Nm.uOldState = bSelect ? 0 : LVIS_SELECTED;
        Nm.uNewState = bSelect ? LVIS_SELECTED : 0;
        LRESULT Res;
        pPane->HandleNotify(&Nm.hdr, &Res);
    }

    void Notify(UINT Code, int Index)
    {
        ListView_SetItemState(hList, Index, LVIS_SELECTED, LVIS_SELECTED);
        NMHDR Hdr;
        Hdr.hwndFrom = hList;
        Hdr.idFrom = 0;
        Hdr.code = Code;
        LRESULT Res;
        pPane->HandleNotify(&Hdr, &Res);
    }
};

static BOOL
register_frame_class(void)
{
    WNDCLASSW wc = { 0 };
    INITCOMMONCONTROLSEX Icc = { sizeof(Icc), ICC_LISTVIEW_CLASSES };
    InitCommonControlsEx(&Icc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MmcResultTestFrame";
    return RegisterClassW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

static void
test_list_view(void)
{
    RESULT_SETUP S;
    HRESULT hr;
    BOOL b;

    ok(S.Create(1), "the view was not set up\n");
    if (!S.pPane)
        return;

    hr = S.pPane->ShowNode(S.RootHandle);
    ok(hr == S_OK, "ShowNode: 0x%lx\n", hr);
    ok(g_Test.Components == 1, "one component for the view: %d\n", g_Test.Components);
    ok(LogPos("C.Initialize") >= 0 && LogPos("C.Initialize") < LogPos("C.ADD_IMAGES"), "Initialize before ADD_IMAGES\n");
    ok(LogPos("C.ADD_IMAGES") < LogPos("C.SHOW:1"), "ADD_IMAGES before SHOW\n");
    ok(LogPos("C.SHOW:1") < LogPos("C.SELECT:scope:1:0"), "SHOW before the scope item is selected\n");
    ok(S.pPane->CurrentNode() == S.RootHandle, "the root is the current node\n");
    ok(g_Test.ImageHr[0] == S_OK && g_Test.ImageHr[1] == S_OK, "images: 0x%lx 0x%lx\n", g_Test.ImageHr[0], g_Test.ImageHr[1]);
    ok(ImageList_GetImageCount((HIMAGELIST)SendMessageW(S.hList, LVM_GETIMAGELIST, LVSIL_SMALL, 0)) == 8,
       "the result images: icon at 2 and a strip of 3 at 5\n");

    ok(S.Columns() == 2, "two columns: %d\n", S.Columns());
    ok(S.pPane->ItemCount() == 3, "three items: %d\n", S.pPane->ItemCount());
    ok(S.TextAt(0, 0) == L"beta" && S.TextAt(1, 0) == L"alpha", "text by value: %S %S\n", (PCWSTR)S.TextAt(0, 0), (PCWSTR)S.TextAt(1, 0));
    ok(S.TextAt(2, 0) == L"cb0-3", "text by callback: %S\n", (PCWSTR)S.TextAt(2, 0));
    ok(S.TextAt(0, 1) == L"cb1-1", "other columns come from the snap-in: %S\n", (PCWSTR)S.TextAt(0, 1));
    ok(LogContains("C.GetDisplayInfo:str"), "GetDisplayInfo was asked\n");

    /* the list view asks for text and images of callback items */
    {
        NMLVDISPINFOW Info;
        WCHAR Text[40];
        LRESULT Res;
        memset(&Info, 0, sizeof(Info));
        Info.hdr.hwndFrom = S.hList;
        Info.hdr.code = LVN_GETDISPINFOW;
        Info.item.mask = LVIF_TEXT | LVIF_IMAGE;
        Info.item.iItem = 2;
        Info.item.lParam = S.HandleAt(2);
        Info.item.pszText = Text;
        Info.item.cchTextMax = _countof(Text);
        b = S.pPane->HandleNotify(&Info.hdr, &Res);
        ok(b && wcscmp(Text, L"cb0-3") == 0 && Info.item.iImage == 7, "LVN_GETDISPINFO: %S image %d\n", Text, Info.item.iImage);
        Info.item.iItem = 0;
        Info.item.lParam = S.HandleAt(0);
        Info.item.iImage = -5;
        S.pPane->HandleNotify(&Info.hdr, &Res);
        ok(wcscmp(Text, L"beta") == 0 && Info.item.iImage == 0, "an item with its own text and image: %S %d\n", Text, Info.item.iImage);
        Info.item.lParam = 0x1234;      /* a handle that was never given out */
        Info.item.iItem = 99;
        Text[0] = L'x';
        b = S.pPane->HandleNotify(&Info.hdr, &Res);
        ok(b && Text[0] == L'x', "an unknown item is ignored\n");
    }

    /* handles */
    HRESULTITEM Id = 0;
    hr = g_Test.Result->FindItemByLParam(2, &Id);
    ok(hr == S_OK && Id == g_Test.ItemIds[1], "FindItemByLParam: 0x%lx %ld\n", hr, (long)Id);
    hr = g_Test.Result->FindItemByLParam(99, &Id);
    ok(hr != S_OK && Id == 0, "an item that is not there: 0x%lx\n", hr);
    ok(g_Test.Result->FindItemByLParam(1, NULL) == E_POINTER, "NULL out\n");

    RESULTDATAITEM Rdi;
    memset(&Rdi, 0, sizeof(Rdi));
    Rdi.mask = RDI_STR | RDI_PARAM | RDI_IMAGE;
    Rdi.itemID = g_Test.ItemIds[1];
    hr = g_Test.Result->GetItem(&Rdi);
    ok(hr == S_OK && Rdi.lParam == 2 && Rdi.str && wcscmp(Rdi.str, L"alpha") == 0, "GetItem: 0x%lx %ld\n", hr, (long)Rdi.lParam);
    memset(&Rdi, 0, sizeof(Rdi));
    Rdi.mask = RDI_STR;
    Rdi.itemID = 0x12345678;
    ok(g_Test.Result->GetItem(&Rdi) == E_INVALIDARG, "forged item id\n");
    ok(g_Test.Result->GetItem(NULL) == E_POINTER, "GetItem NULL\n");

    /* argument checks */
    ok(g_Test.Result->InsertItem(NULL) == E_POINTER, "InsertItem NULL\n");
    memset(&Rdi, 0, sizeof(Rdi));
    Rdi.mask = RDI_STR;
    Rdi.str = NULL;
    ok(g_Test.Result->InsertItem(&Rdi) == E_POINTER, "a NULL string\n");
    Rdi.mask = RDI_STR | RDI_IMAGE;
    Rdi.str = (LPOLESTR)L"x";
    Rdi.nImage = 100000;
    ok(g_Test.Result->InsertItem(&Rdi) == E_INVALIDARG, "an image index out of range\n");
    Rdi.mask = RDI_STR;
    Rdi.bScopeItem = TRUE;
    ok(g_Test.Result->InsertItem(&Rdi) == E_INVALIDARG, "snap-ins insert no scope items here\n");
    ok(S.pPane->ItemCount() == 3, "failed inserts add nothing\n");
    ok(g_Test.Result->ModifyItemState(77, 0, LVIS_SELECTED, 0) == E_INVALIDARG, "bad index\n");
    ok(g_Test.Result->SetItemCount(10, 0) == E_NOTIMPL, "virtual lists are not built\n");
    ok(g_Test.Result->UpdateItem(0x777) == E_INVALIDARG, "UpdateItem with a forged id\n");
    ok(g_Test.Result->UpdateItem(g_Test.ItemIds[0]) == S_OK, "UpdateItem\n");

    /* SetItem */
    memset(&Rdi, 0, sizeof(Rdi));
    Rdi.mask = RDI_STR | RDI_PARAM;
    Rdi.itemID = g_Test.ItemIds[0];
    Rdi.str = (LPOLESTR)L"gamma";
    Rdi.lParam = 11;
    ok(g_Test.Result->SetItem(&Rdi) == S_OK, "SetItem\n");
    ok(S.TextAt(0, 0) == L"gamma", "the text changed\n");
    hr = g_Test.Result->FindItemByLParam(11, &Id);
    ok(hr == S_OK && Id == g_Test.ItemIds[0], "the parameter changed\n");
    Rdi.nCol = 1;
    ok(g_Test.Result->SetItem(&Rdi) == E_INVALIDARG, "text of another column is not stored\n");

    /* selection and verbs */
    BOOL bState = TRUE;
    ok(g_Test.Verb->GetVerbState(MMC_VERB_DELETE, ENABLED, &bState) == S_OK && !bState, "no verb enabled after the scope item\n");
    S.Select(1, TRUE);
    ok(LogContains("C.SELECT:item:1:2"), "MMCN_SELECT for the item: %s\n", g_Test.Log);
    ok(g_Test.Verb->GetVerbState(MMC_VERB_DELETE, ENABLED, &bState) == S_OK && bState, "Delete enabled by the snap-in\n");
    ok(S.pPane->Verbs()->IsEnabled(MMC_VERB_DELETE) && !S.pPane->Verbs()->IsEnabled(MMC_VERB_RENAME), "what a menu sees\n");
    MMC_CONSOLE_VERB Def = MMC_VERB_NONE;
    ok(g_Test.Verb->GetDefaultVerb(&Def) == S_OK && Def == MMC_VERB_PROPERTIES, "default verb\n");
    S.Select(1, FALSE);
    ok(LogContains("C.SELECT:item:0:2"), "MMCN_SELECT for the deselection\n");
    ok(g_Test.Verb->GetVerbState((MMC_CONSOLE_VERB)0x9999, ENABLED, &bState) == E_INVALIDARG, "a verb that does not exist\n");
    ok(g_Test.Verb->GetVerbState(MMC_VERB_COPY, (MMC_BUTTON_STATE)0x300, &bState) == E_INVALIDARG, "a state that does not exist\n");
    ok(g_Test.Verb->GetVerbState(MMC_VERB_COPY, ENABLED, NULL) == E_POINTER, "NULL state\n");
    ok(g_Test.Verb->SetVerbState(MMC_VERB_COPY, HIDDEN, TRUE) == S_OK && S.pPane->Verbs()->IsHidden(MMC_VERB_COPY), "hidden\n");
    ok(g_Test.Verb->SetDefaultVerb((MMC_CONSOLE_VERB)0x1) == E_INVALIDARG, "bad default verb\n");

    /* double click */
    S.Notify(NM_DBLCLK, 1);
    ok(LogContains("C.DBLCLICK:2"), "MMCN_DBLCLICK reached the snap-in\n");

    /* sorting by the text of a column */
    /* the texts come from the snap-in once per item, before the sort: not from inside the comparison */
    int AsksBefore = LogCount("C.GetDisplayInfo:str");
    ok(g_Test.Result->Sort(0, 0, 0) == S_OK, "Sort\n");
    ok(LogCount("C.GetDisplayInfo:str") - AsksBefore == 1, "the snap-in was asked for the text of its one callback item once: %d\n",
       LogCount("C.GetDisplayInfo:str") - AsksBefore);
    ok(S.TextAt(0, 0) == L"alpha" && S.TextAt(1, 0) == L"cb0-3" && S.TextAt(2, 0) == L"gamma",
       "sorted ascending: %S %S %S\n", (PCWSTR)S.TextAt(0, 0), (PCWSTR)S.TextAt(1, 0), (PCWSTR)S.TextAt(2, 0));
    ok(g_Test.Result->Sort(0, RSI_DESCENDING, 0) == S_OK, "Sort descending\n");
    ok(S.TextAt(0, 0) == L"gamma" && S.TextAt(2, 0) == L"alpha", "sorted descending\n");
    ok(g_Test.Result->Sort(7, 0, 0) == E_INVALIDARG, "a column that is not there\n");

    /* GetColumnFilter: not supported, and the out values are defined */
    DWORD FilterType = 0x1234;
    MMC_FILTERDATA FilterData;
    memset(&FilterData, 0xAA, sizeof(FilterData));
    HRESULT hrFilter = g_Test.Header->GetColumnFilter(0, &FilterType, &FilterData);
    ok(hrFilter == E_NOTIMPL, "GetColumnFilter: 0x%lx\n", hrFilter);
    ok(FilterType == 0 && FilterData.pszText == NULL && FilterData.cchTextMax == 0 && FilterData.lValue == 0,
       "the out values were cleared: %lu\n", FilterType);

    /* view modes */
    long Mode = -1;
    long Modes[4] = { MMCLV_VIEWSTYLE_ICON, MMCLV_VIEWSTYLE_SMALLICON, MMCLV_VIEWSTYLE_LIST, MMCLV_VIEWSTYLE_REPORT };
    DWORD Styles[4] = { LVS_ICON, LVS_SMALLICON, LVS_LIST, LVS_REPORT };
    for (int i = 0; i < 4; i++)
    {
        ok(g_Test.Result->SetViewMode(Modes[i]) == S_OK, "SetViewMode %ld\n", Modes[i]);
        ok(g_Test.Result->GetViewMode(&Mode) == S_OK && Mode == Modes[i], "GetViewMode %ld\n", Mode);
        ok((GetWindowLongW(S.hList, GWL_STYLE) & LVS_TYPEMASK) == Styles[i], "the list has the style\n");
    }
    ok(g_Test.Result->SetViewMode(77) == E_INVALIDARG, "an unknown mode\n");
    ok(g_Test.Result->ModifyViewStyle(MMC_SINGLESEL, (MMC_RESULT_VIEW_STYLE)0) == S_OK &&
       (GetWindowLongW(S.hList, GWL_STYLE) & LVS_SINGLESEL), "single selection\n");
    ok(g_Test.Result->ModifyViewStyle((MMC_RESULT_VIEW_STYLE)0, MMC_SINGLESEL) == S_OK &&
       !(GetWindowLongW(S.hList, GWL_STYLE) & LVS_SINGLESEL), "multiple selection again\n");

    /* columns */
    LPOLESTR pText = NULL;
    ok(g_Test.Header->GetColumnText(0, &pText) == S_OK && pText && wcscmp(pText, L"Name") == 0, "column text\n");
    CoTaskMemFree(pText);
    ok(g_Test.Header->GetColumnText(5, &pText) == E_INVALIDARG && pText == NULL, "a column that is not there\n");
    ok(g_Test.Header->GetColumnText(0, NULL) == E_POINTER, "NULL out\n");
    ok(g_Test.Header->SetColumnText(1, L"Bytes") == S_OK, "SetColumnText\n");
    ok(g_Test.Header->GetColumnText(1, &pText) == S_OK && wcscmp(pText, L"Bytes") == 0, "the new text\n");
    CoTaskMemFree(pText);
    int Width = 0;
    ok(g_Test.Header->GetColumnWidth(1, &Width) == S_OK && Width == 60, "width %d\n", Width);
    ok(g_Test.Header->SetColumnWidth(1, 90) == S_OK && g_Test.Header->GetColumnWidth(1, &Width) == S_OK && Width == 90, "new width %d\n", Width);
    ok(g_Test.Header->InsertColumn(10, L"x", LVCFMT_LEFT, 10) == E_INVALIDARG, "insert past the end\n");
    ok(g_Test.Header->InsertColumn(0, NULL, LVCFMT_LEFT, 10) == E_POINTER, "NULL title\n");
    ok(g_Test.Header->InsertColumn(2, L"Third", LVCFMT_RIGHT, AUTO_WIDTH) == S_OK && S.Columns() == 3, "a third column\n");
    ok(g_Test.Header->DeleteColumn(2) == S_OK && S.Columns() == 2, "delete it\n");
    ok(g_Test.Header->DeleteColumn(2) == E_INVALIDARG, "delete a column that is not there\n");
    ok(g_Test.Header->SetChangeTimeOut(100) == E_NOTIMPL, "filter bars are not built\n");

    /* delete items */
    ok(g_Test.Result->DeleteItem(g_Test.ItemIds[0], 0) == S_OK, "DeleteItem\n");
    ok(S.pPane->ItemCount() == 2, "two left\n");
    ok(g_Test.Result->DeleteItem(g_Test.ItemIds[0], 0) == E_INVALIDARG, "the id is stale now\n");
    ok(g_Test.Result->DeleteItem(0x12345678, 0) == E_INVALIDARG, "a forged id\n");
    ok(g_Test.Result->DeleteAllRsltItems() == S_OK && S.pPane->ItemCount() == 0, "DeleteAllRsltItems\n");
    ok(g_Test.Result->DeleteItem(g_Test.ItemIds[1], 0) == E_INVALIDARG, "ids of deleted items are stale\n");

    /* the snap-in is told about changes and refresh */
    hr = S.pPane->ViewChange(NULL, 5, 9);
    ok(hr == S_OK && LogContains("C.VIEW_CHANGE") && g_Test.LastViewChangeArg == 5 && g_Test.LastViewChangeHint == 9, "MMCN_VIEW_CHANGE\n");
    ok(S.pPane->Refresh() == S_OK && LogContains("C.REFRESH"), "MMCN_REFRESH\n");

    /* the console gives the same verb object and an image list of the pane */
    IConsoleVerb *pVerb = NULL;
    ok(g_Test.ViewConsole->QueryConsoleVerb(&pVerb) == S_OK && pVerb == g_Test.Verb, "one verb object\n");
    if (pVerb)
        pVerb->Release();
    IUnknown *pView = (IUnknown *)1;
    ok(g_Test.ViewConsole->QueryResultView(&pView) == E_NOINTERFACE && pView == NULL, "a list view is not a COM object\n");
    ok(g_Test.ViewConsole->SetHeader(NULL) == S_OK, "SetHeader\n");
    ok(g_Test.ViewConsole->UpdateAllViews(NULL, 0, 0) == S_OK && S.Host.Updates == 1, "the console forwards UpdateAllViews to the program\n");

    /* leaving the node */
    hr = S.pPane->ShowNode(0);
    ok(hr == S_OK && LogContains("C.SHOW:0") && S.pPane->CurrentNode() == 0, "the pane is hidden: 0x%lx\n", hr);
    ok(g_Test.Result->DeleteAllRsltItems() == E_UNEXPECTED, "the snap-in has no result pane while it is not shown\n");
    ok(g_Test.Header->InsertColumn(0, L"x", 0, 10) == E_UNEXPECTED, "no header either\n");
    ok(S.pPane->ShowNode(0x4242) == E_INVALIDARG, "a handle that was never given out\n");
}

static void
test_scope_rows(void)
{
    RESULT_SETUP S;
    ok(S.Create(1), "the view was not set up\n");
    if (!S.pPane)
        return;

    ok(S.pInstance->Expand(S.RootHandle) == S_OK, "expand\n");
    ok(S.pPane->ShowNode(S.RootHandle) == S_OK, "show\n");
    ok(S.pPane->ItemCount() == 6, "three scope children and three items: %d\n", S.pPane->ItemCount());
    ok(S.TextAt(0, 0) == L"Child A" && S.TextAt(1, 0) == L"Child B", "the scope rows come first: %S\n", (PCWSTR)S.TextAt(0, 0));
    ok(S.TextAt(2, 0) == L"Callback name", "a child with a callback name: %S\n", (PCWSTR)S.TextAt(2, 0));

    /* a snap-in cannot touch a scope row */
    RESULTDATAITEM Rdi;
    memset(&Rdi, 0, sizeof(Rdi));
    Rdi.mask = RDI_STR;
    Rdi.itemID = S.HandleAt(0);
    ok(g_Test.Result->SetItem(&Rdi) == E_INVALIDARG, "SetItem on a scope row\n");
    ok(g_Test.Result->DeleteItem(S.HandleAt(0), 0) == E_INVALIDARG, "DeleteItem on a scope row\n");

    /* opening a scope row asks the program to select the node */
    S.Notify(NM_DBLCLK, 1);
    ok(S.Host.Selected == g_Test.Children[1] && S.Host.Selected != 0, "double click on a scope row selects the node\n");
    ok(!LogContains("C.DBLCLICK"), "the snap-in is not asked about a scope row\n");

    /* a node that goes while it is shown */
    S.pPane->NodeDeleting(S.RootHandle);
    ok(S.pPane->CurrentNode() == 0 && S.pPane->ItemCount() == 0 && LogContains("C.SHOW:0"), "the pane stops showing a deleted node\n");
}

static void
test_default_column(void)
{
    RESULT_SETUP S;
    ResetHostTest();
    g_Test.NoColumns = TRUE;
    ok(S.Create(1), "setup\n");
    if (!S.pPane)
        return;
    g_Test.NoColumns = TRUE;
    ok(S.pPane->ShowNode(S.RootHandle) == S_OK, "show\n");
    ok(S.Columns() == 1, "a list without columns gets the default one: %d\n", S.Columns());
}

static void
test_two_views(void)
{
    RESULT_SETUP S;
    ok(S.Create(1), "setup\n");
    if (!S.pPane)
        return;

    HWND hList2 = CreateWindowExW(0, WC_LISTVIEWW, L"", WS_CHILD | LVS_REPORT, 0, 0, 100, 100, S.hFrame, NULL, GetModuleHandleW(NULL), NULL);
    CResultPane *pPane2 = new CResultPane(&S.Tree, &S.Host);
    ok(pPane2->Attach(hList2, S.hFrame, L"Default"), "second view\n");

    ok(S.pPane->ShowNode(S.RootHandle) == S_OK, "first\n");
    IResultData2 *pFirst = g_Test.Result;
    pFirst->AddRef();
    ok(pPane2->ShowNode(S.RootHandle) == S_OK, "second\n");
    ok(g_Test.Components == 2, "one component for each view: %d\n", g_Test.Components);
    ok(g_Test.Result != pFirst, "each component has its own result data\n");
    ok(S.pPane->ItemCount() == 3 && pPane2->ItemCount() == 3, "each view has its own items\n");

    /* what one component does to its view does not touch the other */
    ok(g_Test.Result->DeleteAllRsltItems() == S_OK && pPane2->ItemCount() == 0 && S.pPane->ItemCount() == 3, "separate lists\n");
    ok(pFirst->DeleteAllRsltItems() == S_OK && S.pPane->ItemCount() == 0, "the first one\n");

    /* closing one view destroys its component only */
    delete pPane2;
    ok(LogCount("C.Destroy") == 1, "one component destroyed: %d\n", LogCount("C.Destroy"));
    ok(pFirst->DeleteAllRsltItems() == S_OK, "the first view still works\n");
    pFirst->Release();
    DestroyWindow(hList2);

    /* the instance goes: the other component is destroyed, nothing is sent to it */
    delete S.pInstance;
    S.pInstance = NULL;
    ok(LogCount("C.Destroy") == 2, "both components destroyed: %d\n", LogCount("C.Destroy"));
    ok(S.pPane->CurrentOwner() == NULL && S.pPane->CurrentNode() == 0, "the view dropped the snap-in\n");
    ok(g_Test.Result->DeleteAllRsltItems() == E_UNEXPECTED, "a console object of a snap-in that is gone\n");
    ok(g_Test.Header->DeleteColumn(0) == E_UNEXPECTED, "its header too\n");
    ok(S.pPane->ShowNode(S.RootHandle) == S_OK || TRUE, "showing the node of a gone snap-in does not crash\n");
}

static void
test_view_closes_first(void)
{
    RESULT_SETUP S;
    ok(S.Create(1), "setup\n");
    if (!S.pPane)
        return;

    ok(S.pPane->ShowNode(S.RootHandle) == S_OK, "show\n");
    IResultData2 *pResult = g_Test.Result;
    pResult->AddRef();
    IConsoleVerb *pVerb = g_Test.Verb;
    pVerb->AddRef();

    delete S.pPane;
    S.pPane = NULL;
    ok(LogContains("C.SHOW:0"), "the snap-in is told that its pane goes\n");
    ok(LogCount("C.Destroy") == 1, "the component is destroyed with the view\n");
    ok(pResult->DeleteAllRsltItems() == E_UNEXPECTED, "console object after the view is gone\n");
    BOOL b;
    ok(pVerb->GetVerbState(MMC_VERB_COPY, ENABLED, &b) == E_UNEXPECTED, "verb object after the view is gone\n");
    pVerb->Release();
    pResult->Release();
}

static void
test_ocx_view(BOOL bComponent2)
{
    RESULT_SETUP S;
    DWORD dwCookie;

    ResetHostTest();
    g_Test.UseComponent2 = bComponent2;
    ok(RegisterHostTestOcx(&dwCookie), "the control class\n");
    ok(S.Create(2), "setup\n");
    if (!S.pPane)
    {
        RevokeHostTestOcx(&dwCookie);
        return;
    }
    g_Test.UseComponent2 = bComponent2;

    HRESULT hr = S.pPane->ShowNode(S.RootHandle);
    ok(hr == S_OK, "ShowNode: 0x%lx\n", hr);
    ok(LogContains("C.GetResultViewType2") == bComponent2, "which interface asked for the view type\n");
    ok(S.pPane->IsControlView(), "the view is a control\n");
    if (!bComponent2)
    {
        ok(LogContains("C.INITOCX:private"), "MMCN_INITOCX came with an IUnknown that answers the private interface: %s\n", g_Test.Log);
        ok(LogPos("C.INITOCX") < LogPos("C.SHOW:1"), "the control is set up before MMCN_SHOW\n");
    }
    else
    {
        /* IComponent2: the snap-in made the control and returned it; the console hosts that one, sends no MMCN_INITOCX
           and does not read the description string as a class id */
        ok(LogContains("C.MadeControl"), "the snap-in made its control: %s\n", g_Test.Log);
        ok(!LogContains("C.INITOCX"), "no MMCN_INITOCX for a control the snap-in made: %s\n", g_Test.Log);
        ok(LogPos("C.MadeControl") < LogPos("C.SHOW:1"), "the control is there before MMCN_SHOW\n");
    }
    ok(g_Test.Ocx != NULL, "the control was kept\n");

    HWND hHost = S.pPane->ControlHostWindow();
    ok(hHost != NULL && IsWindow(hHost), "the host window of the control\n");
    ok(!(GetWindowLongW(S.hList, GWL_STYLE) & WS_VISIBLE), "the list is hidden\n");
    ok(hHost && (GetWindowLongW(hHost, GWL_STYLE) & WS_VISIBLE), "the control is shown\n");

    IHostTestOcx *pOcx = NULL;
    if (g_Test.Ocx)
        g_Test.Ocx->QueryInterface(IID_IHostTestOcx, (void **)&pOcx);
    ok(pOcx != NULL, "the control answers its own interface\n");
    if (pOcx)
    {
        HWND hControl = pOcx->GetControlWindow();
        ok(hControl && GetParent(hControl) == hHost, "the control window is a child of the host window\n");
        RECT rc;
        GetClientRect(hControl, &rc);
        ok(rc.right == 300 && rc.bottom == 200, "the control fills the pane: %ldx%ld\n", rc.right, rc.bottom);

        RECT rcNew = { 0, 0, 420, 260 };
        S.pPane->SetRect(&rcNew);
        GetClientRect(hControl, &rc);
        ok(rc.right == 420 && rc.bottom == 260, "the control follows the pane: %ldx%ld\n", rc.right, rc.bottom);

        IUnknown *pView = NULL, *pA = NULL, *pB = NULL;
        ok(g_Test.ViewConsole->QueryResultView(&pView) == S_OK && pView != NULL, "QueryResultView gives the control\n");
        if (pView)
        {
            pView->QueryInterface(IID_IUnknown, (void **)&pA);
            g_Test.Ocx->QueryInterface(IID_IUnknown, (void **)&pB);
            ok(pA == pB, "it is the same control\n");
            if (pA)
                pA->Release();
            if (pB)
                pB->Release();
            pView->Release();
        }

        ok(S.pPane->ItemCount() == 0, "no list items in a control view\n");

        /* leaving the node takes the control away */
        ok(S.pPane->ShowNode(0) == S_OK, "hide\n");
        ok(!S.pPane->IsControlView() && S.pPane->ControlHostWindow() == NULL, "the control is gone\n");
        ok(!IsWindow(hControl), "the control window was destroyed\n");
        pOcx->Release();
    }

    RevokeHostTestOcx(&dwCookie);
}

static void
test_ocx_missing(void)
{
    RESULT_SETUP S;

    /* the snap-in names a control that is not registered: the pane shows an empty list and nothing crashes */
    ok(S.Create(2), "setup\n");
    if (!S.pPane)
        return;
    HRESULT hr = S.pPane->ShowNode(S.RootHandle);
    ok(hr == S_OK, "ShowNode without the control class: 0x%lx\n", hr);
    ok(!S.pPane->IsControlView() && S.pPane->ControlHostWindow() == NULL, "no control\n");
    ok(LogContains("C.SHOW:1"), "the snap-in is still shown\n");
}

static void
test_ocx_bad_class_string(void)
{
    RESULT_SETUP S;

    /* a view type in braces that is no class id goes nowhere: an empty list, no crash, no control */
    ok(S.Create(2), "setup\n");
    if (!S.pPane)
        return;
    g_Test.BadViewType = TRUE;
    HRESULT hr = S.pPane->ShowNode(S.RootHandle);
    ok(hr == S_OK, "ShowNode: 0x%lx\n", hr);
    ok(!S.pPane->IsControlView() && S.pPane->ControlHostWindow() == NULL, "no control\n");
    ok(!LogContains("C.INITOCX"), "no MMCN_INITOCX\n");
}

/* the class id of the control comes as the snap-in wrote it; the control is made all the same.
   This row does not fail without the change it goes with (ATL reads both written forms); it guards the new path. */
static void
test_ocx_class_string_forms(void)
{
    RESULT_SETUP S;
    DWORD dwCookie;

    ResetHostTest();
    ok(RegisterHostTestOcx(&dwCookie), "the control class\n");
    ok(S.Create(2), "setup\n");
    if (!S.pPane)
    {
        RevokeHostTestOcx(&dwCookie);
        return;
    }
    g_Test.LowerViewType = TRUE;
    ok(S.pPane->ShowNode(S.RootHandle) == S_OK, "show\n");
    ok(S.pPane->IsControlView() && S.pPane->ControlHostWindow() != NULL, "the control, from a class id in lower case\n");
    ok(LogContains("C.INITOCX"), "and it was given to the snap-in\n");
    RevokeHostTestOcx(&dwCookie);
}

static void
test_notifications_of_others(void)
{
    RESULT_SETUP S;
    ok(S.Create(1), "setup\n");
    if (!S.pPane)
        return;

    LRESULT Res = 5;
    NMHDR Hdr;
    Hdr.hwndFrom = S.hFrame;
    Hdr.idFrom = 0;
    Hdr.code = LVN_ITEMCHANGED;
    ok(!S.pPane->HandleNotify(&Hdr, &Res) && Res == 0, "a notification of another window is not taken\n");
    ok(!S.pPane->HandleNotify(NULL, &Res), "NULL header\n");

    /* before anything is shown */
    NMLISTVIEW Nm;
    memset(&Nm, 0, sizeof(Nm));
    Nm.hdr.hwndFrom = S.hList;
    Nm.hdr.code = LVN_ITEMCHANGED;
    Nm.iItem = 40;
    Nm.uChanged = LVIF_STATE;
    Nm.uNewState = LVIS_SELECTED;
    S.pPane->HandleNotify(&Nm.hdr, &Res);
    Nm.hdr.code = NM_DBLCLK;
    S.pPane->HandleNotify(&Nm.hdr, &Res);
    Nm.hdr.code = LVN_COLUMNCLICK;
    S.pPane->HandleNotify(&Nm.hdr, &Res);
    ok(g_Test.Components == 0, "nothing was created by notifications\n");
    ok(S.pPane->ViewChange(NULL, 0, 0) == S_FALSE && S.pPane->Refresh() == S_FALSE, "nothing shown, nothing to update\n");
}

/* The busy tests: a call of the snap-in (or its control) closes the view, and runs a message loop; the view may only
   go when the call has returned */
struct BUSY_CTX
{
    RESULT_SETUP *pSetup;
    HWND hControl;
    int DestroysInside;
    int AliveInside;
    int Called;
};

static BUSY_CTX g_Busy;

static void
pump_messages(DWORD Ms)
{
    DWORD Start = GetTickCount();
    MSG Msg;
    while (GetTickCount() - Start < Ms)
    {
        while (PeekMessageW(&Msg, NULL, 0, 0, PM_REMOVE))
        {
            TranslateMessage(&Msg);
            DispatchMessageW(&Msg);
        }
        Sleep(5);
    }
}

static void
close_view_inside(void)
{
    g_Busy.Called++;
    CResultPane *pPane = g_Busy.pSetup->pPane;
    g_Busy.pSetup->pPane = NULL;
    CResultPane::DeleteSafely(pPane);
    pump_messages(100);
    g_Busy.DestroysInside = LogCount("C.Destroy");
    g_Busy.AliveInside = g_Busy.hControl ? IsWindow(g_Busy.hControl) : 1;
}

static void
select_hook(void *)
{
    close_view_inside();
}

static void
ocx_hook(HWND)
{
    close_view_inside();
}

static void
test_busy_close_in_notify(void)
{
    RESULT_SETUP S;

    ok(S.Create(1), "setup\n");
    if (!S.pPane)
        return;
    ok(S.pPane->ShowNode(S.RootHandle) == S_OK, "show\n");

    memset(&g_Busy, 0, sizeof(g_Busy));
    g_Busy.pSetup = &S;
    g_Test.SelectHook = select_hook;
    S.Select(0, TRUE);

    ok(g_Busy.Called == 1, "the snap-in was called and closed the view\n");
    ok(g_Busy.DestroysInside == 0, "the component stayed while its call ran: %d\n", g_Busy.DestroysInside);
    ok(S.pPane == NULL, "the view was taken\n");
    ok(LogCount("C.Destroy") == 1, "the component was destroyed once when the call had returned: %d\n", LogCount("C.Destroy"));
}

static void
test_busy_close_in_control(void)
{
    RESULT_SETUP S;
    DWORD dwCookie;

    ResetHostTest();
    ok(RegisterHostTestOcx(&dwCookie), "the control class\n");
    ok(S.Create(2), "setup\n");
    if (!S.pPane)
    {
        RevokeHostTestOcx(&dwCookie);
        return;
    }
    ok(S.pPane->ShowNode(S.RootHandle) == S_OK, "show\n");

    IHostTestOcx *pOcx = NULL;
    HWND hControl = NULL;
    if (g_Test.Ocx)
        g_Test.Ocx->QueryInterface(IID_IHostTestOcx, (void **)&pOcx);
    ok(pOcx != NULL, "the control\n");
    if (pOcx)
    {
        hControl = pOcx->GetControlWindow();
        pOcx->Release();
    }

    if (hControl)
    {
        memset(&g_Busy, 0, sizeof(g_Busy));
        g_Busy.pSetup = &S;
        g_Busy.hControl = hControl;
        g_OcxMessageHook = ocx_hook;
        /* the control, in its own window procedure, has the view closed and runs a modal loop */
        SendMessageW(hControl, HOST_TEST_OCX_HOOK_MSG, 0, 0);

        ok(g_Busy.Called == 1, "the control called\n");
        ok(g_Busy.AliveInside == 1, "the control window stayed while its procedure ran\n");
        ok(g_Busy.DestroysInside == 0, "the component stayed too: %d\n", g_Busy.DestroysInside);
        ok(!IsWindow(hControl), "the control went when the call returned\n");
        ok(LogCount("C.Destroy") == 1, "the component was destroyed once: %d\n", LogCount("C.Destroy"));
    }
    RevokeHostTestOcx(&dwCookie);
}

static void
rects_hook(void)
{
    close_view_inside();
}

/* the window that holds the control passes a new size on to the control: the control runs inside it */
static void
test_busy_close_in_host_window(void)
{
    RESULT_SETUP S;
    DWORD dwCookie;

    ResetHostTest();
    ok(RegisterHostTestOcx(&dwCookie), "the control class\n");
    ok(S.Create(2), "setup\n");
    if (!S.pPane)
    {
        RevokeHostTestOcx(&dwCookie);
        return;
    }
    ok(S.pPane->ShowNode(S.RootHandle) == S_OK, "show\n");

    HWND hHost = S.pPane->ControlHostWindow();
    ok(hHost != NULL, "the window that holds the control\n");
    if (hHost)
    {
        RECT Rect;
        GetWindowRect(hHost, &Rect);
        memset(&g_Busy, 0, sizeof(g_Busy));
        g_Busy.pSetup = &S;
        g_Busy.hControl = hHost;
        g_OcxRectsHook = rects_hook;
        MoveWindow(hHost, 0, 0, Rect.right - Rect.left + 7, Rect.bottom - Rect.top + 5, TRUE);

        ok(g_Busy.Called == 1, "the control was given a new rectangle\n");
        ok(g_Busy.AliveInside == 1, "the window stayed while the control ran\n");
        ok(g_Busy.DestroysInside == 0, "the component stayed too: %d\n", g_Busy.DestroysInside);
        ok(!IsWindow(hHost), "the window went when the call returned\n");
        ok(LogCount("C.Destroy") == 1, "the component was destroyed once: %d\n", LogCount("C.Destroy"));
    }
    g_OcxRectsHook = NULL;
    RevokeHostTestOcx(&dwCookie);
}

static WNDPROC g_BelowTop;
static int g_SiteClearedInDestroy;

static LRESULT CALLBACK
top_subclass_proc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    LRESULT Res = CallWindowProcW(g_BelowTop, hWnd, Msg, wParam, lParam);
    if (Msg == WM_DESTROY)
        g_SiteClearedInDestroy = g_OcxSiteCleared;
    return Res;
}

/* Someone else puts a window procedure on top of the guard of the window that holds the control. The guard cannot be
   taken out then; it must still pass every message on to the procedure of ATL below it (ATL lets go of the control when
   the window is destroyed). */
static void
test_guard_with_foreign_subclass(void)
{
    RESULT_SETUP S;
    DWORD dwCookie;

    ResetHostTest();
    ok(RegisterHostTestOcx(&dwCookie), "the control class\n");
    ok(S.Create(2), "setup\n");
    if (!S.pPane)
    {
        RevokeHostTestOcx(&dwCookie);
        return;
    }
    ok(S.pPane->ShowNode(S.RootHandle) == S_OK, "show\n");
    HWND hHost = S.pPane->ControlHostWindow();
    ok(hHost != NULL, "the window that holds the control\n");
    if (hHost)
    {
        g_BelowTop = (WNDPROC)SetWindowLongPtrW(hHost, GWLP_WNDPROC, (LONG_PTR)top_subclass_proc);
        g_OcxSiteCleared = 0;
        g_SiteClearedInDestroy = -1;
        ok(S.pPane->ShowNode(0) == S_OK, "hide the node: the control and its window go\n");
        ok(!IsWindow(hHost), "the window is gone\n");
        ok(g_SiteClearedInDestroy == 1, "ATL's procedure still got WM_DESTROY through the guard: %d\n", g_SiteClearedInDestroy);
    }
    RevokeHostTestOcx(&dwCookie);
}

/* what the snap-in is told about the window being active is kept for each component, not for the pane */
static void
test_activate_per_component(void)
{
    RESULT_SETUP S;
    CSnapinInstance *pOther = NULL;
    CScopeNode *pOtherRoot = NULL;

    ok(S.Create(1), "setup\n");
    if (!S.pPane)
        return;
    ok(CSnapinInstance::Create(CLSID_HostTestSnapin, &S.Tree, &pOther) == S_OK, "second snap-in\n");
    ok(S.Tree.CreateStaticNode(pOther, S.pRoot, L"Other", 0, 0, &pOtherRoot) == S_OK, "its node below the first\n");
    pOther->SetStaticNode(pOtherRoot->Handle);
    ok(pOther->Initialize() == S_OK, "initialize\n");

    ok(S.pPane->ShowNode(S.RootHandle) == S_OK, "show the first\n");
    S.pPane->Activate(FALSE);
    ok(LogCount("ACTIVATE") == 0, "a window that was never active is not told it is not\n");
    S.pPane->Activate(TRUE);
    S.pPane->Activate(TRUE);
    ok(LogCount("C1.ACTIVATE:1") == 1 && LogCount("ACTIVATE") == 1, "the first component hears it once: %d\n", LogCount("ACTIVATE"));

    ok(S.pPane->ShowNode(pOtherRoot->Handle) == S_OK, "show the second snap-in's node\n");
    ok(g_Test.Components == 2, "a component of its own: %d\n", g_Test.Components);
    S.pPane->Activate(FALSE);
    ok(LogCount("C2.ACTIVATE") == 0, "the second component was not told it was active, so it is not told it is not\n");
    S.pPane->Activate(TRUE);
    ok(LogCount("C2.ACTIVATE:1") == 1, "it is told when the window is activated\n");
    S.pPane->Activate(FALSE);
    ok(LogCount("C2.ACTIVATE:0") == 1, "and then that it is not\n");

    delete S.pPane;
    S.pPane = NULL;
    delete pOther;
}

START_TEST(MmcResult)
{
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx 0x%lx\n", hr);

    test_ocx_container();

    DWORD Cookies[3] = { 0, 0, 0 };
    if (!register_frame_class())
    {
        skip("cannot register the test window class\n");
    }
    else if (!register_snapin_key(CLSID_HostTestSnapin))
    {
        skip("cannot write the snap-in registration (needs an administrator)\n");
        unregister_snapin_key(CLSID_HostTestSnapin);
    }
    else
    {
        if (RegisterHostTestClasses(Cookies))
        {
            test_list_view();
            test_scope_rows();
            test_default_column();
            test_two_views();
            test_view_closes_first();
            test_ocx_view(FALSE);
            test_ocx_view(TRUE);
            test_ocx_missing();
            test_ocx_bad_class_string();
            test_ocx_class_string_forms();
            test_notifications_of_others();
            test_busy_close_in_notify();
            test_busy_close_in_control();
            test_busy_close_in_host_window();
            test_guard_with_foreign_subclass();
            test_activate_per_component();
        }
        else
            skip("cannot register the test classes\n");
        RevokeHostTestClasses(Cookies);
        unregister_snapin_key(CLSID_HostTestSnapin);
    }

    CoUninitialize();
}
