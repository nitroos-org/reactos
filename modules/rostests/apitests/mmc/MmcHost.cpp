/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests of the console host core: handle table, scope tree, snap-in lifetime, persistence, file reading
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The host core (the mmchost library of mmc.exe) is driven in process: a snap-in that records every call is created
 * through the real CSnapinInstance and calls the real console objects, as a snap-in loaded into mmc.exe would.
 */

#include <apitest.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <objbase.h>
#include <ocidl.h>
#include <mmc.h>

#include "hostpch.h"
#include "MmcHostSnapin.h"

static const WCHAR g_SnapInsKey[] = L"SOFTWARE\\Microsoft\\MMC\\SnapIns\\";
static const HWND g_FakeWindow = (HWND)(ULONG_PTR)0x1234;

/* The console program as the tests play it: records what the tree reports */
class CTestHost : public IScopeHost
{
public:
    int Inserted, Changed, Deleting, IconsAdded, Selected, ExpandRequests, StatusTexts, Updates;
    LONG_PTR SelectedHandle;

    CTestHost() { Reset(); }
    void Reset() { Inserted = Changed = Deleting = IconsAdded = Selected = ExpandRequests = StatusTexts = Updates = 0; SelectedHandle = 0; }

    virtual void NodeInserted(CScopeNode *) { Inserted++; }
    virtual void NodeChanged(CScopeNode *) { Changed++; }
    virtual void NodeDeleting(CScopeNode *) { Deleting++; }
    virtual void NodeExpandRequest(CScopeNode *, BOOL) { ExpandRequests++; }
    virtual void NodeSelectRequest(CScopeNode *pNode) { Selected++; SelectedHandle = pNode->Handle; }
    virtual int AddScopeIcon(HICON) { return 10 + IconsAdded++; }
    virtual HRESULT UpdateAllViews(IDataObject *, LPARAM, LONG_PTR) { Updates++; return S_OK; }
    virtual HWND GetMainWindow() { return g_FakeWindow; }
    virtual int ShowMessage(PCWSTR, PCWSTR, UINT) { return 77; }
    virtual void SetStatusText(PCWSTR) { StatusTexts++; }
};

static void
test_handle_table(void)
{
    CHandleTable Table;
    int Objects[4];
    LONG_PTR h[4];
    int i;

    for (i = 0; i < 4; i++)
    {
        h[i] = Table.Allocate(&Objects[i]);
        ok(h[i] > 0 && h[i] <= 0x7FFFFFFF, "handle %d is a positive 31 bit value: %p\n", i, (void *)h[i]);
        ok(Table.Lookup(h[i]) == &Objects[i], "lookup of handle %d\n", i);
    }
    ok(h[0] != h[1] && h[1] != h[2] && h[2] != h[3], "handles are distinct\n");
    ok(Table.Count() == 4, "count is %lu\n", Table.Count());

    ok(Table.Free(h[1]), "free\n");
    ok(!Table.Free(h[1]), "a second free is refused\n");
    ok(Table.Lookup(h[1]) == NULL, "a freed handle does not look up\n");
    ok(Table.Lookup(h[0]) == &Objects[0], "the others stay\n");

    /* the slot is reused, with another generation: the old handle stays stale */
    LONG_PTR hNew = Table.Allocate(&Objects[1]);
    ok(hNew != h[1], "a reused slot gives another handle\n");
    ok(Table.Lookup(h[1]) == NULL, "the stale handle is still refused\n");
    ok(Table.Lookup(hNew) == &Objects[1], "the new handle works\n");

    /* values that were never handed out */
    ULONG_PTR Bad[] = { 0, (ULONG_PTR)-1, 1, 0x7FFFFFFF, 0x80000000, 0x80000001, (ULONG_PTR)&Objects[0], (ULONG_PTR)h[0] ^ 0x10000,
                        (ULONG_PTR)h[0] ^ 0x40000000, 0xFFFF, 0xFFFE0001, 0x0001FFFF };
    for (i = 0; i < (int)_countof(Bad); i++)
    {
        LONG_PTR Value = (LONG_PTR)Bad[i];
        if (Value == h[0] || Value == h[2] || Value == h[3] || Value == hNew)
            continue;
        ok(Table.Lookup(Value) == NULL, "forged handle %p is refused\n", (void *)Bad[i]);
        ok(!Table.Free(Value), "forged handle %p cannot be freed\n", (void *)Bad[i]);
    }
#ifdef _WIN64
    ok(Table.Lookup(((LONG_PTR)1 << 40) | h[0]) == NULL, "a handle with bits above 31 is refused\n");
    ok(Table.Lookup(((LONG_PTR)-1 << 32) | h[0]) == NULL, "a sign extended handle is refused\n");
#endif

    Table.Free(h[0]);
    Table.Free(h[2]);
    Table.Free(h[3]);
    Table.Free(hNew);
    ok(Table.Count() == 0, "empty again\n");
}

static void
test_handle_table_reuse_order(void)
{
    CHandleTable Table;
    static int Object;
    LONG_PTR h[16], hNew;

    /* 16 slots, all taken; two are freed: the one freed first is the first to be used again */
    for (int i = 0; i < 16; i++)
    {
        h[i] = Table.Allocate(&Object);
        ok(h[i] != 0, "allocate %d\n", i);
    }
    Table.Free(h[3]);
    Table.Free(h[9]);
    hNew = Table.Allocate(&Object);
    ok((hNew & 0xFFFF) == (h[3] & 0xFFFF), "the slot freed first comes back first: %lx, first freed %lx\n", (long)hNew, (long)h[3]);
    ok(Table.Lookup(h[3]) == NULL && Table.Lookup(hNew) == &Object, "the old handle of that slot is refused\n");
    LONG_PTR hNext = Table.Allocate(&Object);
    ok((hNext & 0xFFFF) == (h[9] & 0xFFFF), "then the second one: %lx\n", (long)hNext);
}

static void
test_handle_table_limits(void)
{
    CHandleTable Table;
    static int Object;
    LONG_PTR *pHandles = (LONG_PTR *)malloc((CHandleTable::MaxEntries + 1) * sizeof(LONG_PTR));
    ULONG i;

    if (pHandles == NULL)
    {
        skip("no memory\n");
        return;
    }

    for (i = 0; i < CHandleTable::MaxEntries; i++)
    {
        pHandles[i] = Table.Allocate(&Object);
        if (pHandles[i] == 0)
            break;
    }
    ok(i == CHandleTable::MaxEntries, "the table takes %lu entries\n", i);
    ok(Table.Allocate(&Object) == 0, "a full table gives 0\n");

    for (i = 0; i < CHandleTable::MaxEntries; i++)
        Table.Free(pHandles[i]);
    ok(Table.Count() == 0, "empty after freeing everything\n");

    /* the generation wraps around; a handle is never 0 and never has bit 31 */
    BOOL bOk = TRUE;
    LONG_PTR First = Table.Allocate(&Object);
    Table.Free(First);
    for (i = 0; i < 0x7FFF * 2 + 10; i++)
    {
        LONG_PTR h = Table.Allocate(&Object);
        if (h <= 0 || h > 0x7FFFFFFF)
            bOk = FALSE;
        if (i < 100 && Table.Lookup(First) != NULL)
            bOk = FALSE;
        Table.Free(h);
    }
    ok(bOk, "handles stay in range over many generations\n");

    free(pHandles);
}

static void
test_base64(void)
{
    CAtlStringW Text;
    CByteBuf Data;
    BYTE Bytes[64];
    SIZE_T Size;
    ULONG Seed = 12345;

    ok(Base64Encode((const BYTE *)"foob", 4, Text) == S_OK, "encode\n");
    ok(wcscmp(Text.GetString(), L"Zm9vYg==") == 0, "encoded text: %ls\n", Text.GetString());

    for (Size = 0; Size <= 40; Size++)
    {
        for (SIZE_T i = 0; i < Size; i++)
        {
            Seed = Seed * 1103515245 + 12345;
            Bytes[i] = (BYTE)(Seed >> 16);
        }
        HRESULT hr = Base64Encode(Bytes, Size, Text);
        ok(hr == S_OK, "encode of %lu bytes: 0x%lx\n", (ULONG)Size, hr);
        hr = Base64Decode(Text.GetString(), 1000, Data);
        ok(hr == S_OK, "decode of %lu bytes: 0x%lx\n", (ULONG)Size, hr);
        ok(Data.Size() == Size && (Size == 0 || memcmp(Data.Data(), Bytes, Size) == 0), "round trip of %lu bytes\n", (ULONG)Size);
    }

    ok(Base64Decode(L"Zm9v\r\n YmFy", 100, Data) == S_OK && Data.Size() == 6, "white space is skipped\n");

    static const PCWSTR Bad[] = { L"Zm9v!", L"Zg=", L"Z===", L"Zg==Zg==", L"=Zg=", L"Zg=a", L"Zm9", L"Zm9v\u00e9", L"Z" };
    for (int i = 0; i < (int)_countof(Bad); i++)
    {
        HRESULT hr = Base64Decode(Bad[i], 100, Data);
        ok(hr == E_INVALIDARG, "bad text %d: 0x%lx\n", i, hr);
    }

    HRESULT hr = Base64Decode(L"Zm9vYmFyZm9v", 8, Data);
    ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), "more than the limit: 0x%lx\n", hr);
    hr = Base64Decode(L"Zm9vYmFy", 6, Data);
    ok(hr == S_OK && Data.Size() == 6, "exactly the limit: 0x%lx\n", hr);
}

static BOOL
write_file(PCWSTR pszName, const char *pszText)
{
    HANDLE hFile = CreateFileW(pszName, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD Written;
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    BOOL bOk = WriteFile(hFile, pszText, (DWORD)strlen(pszText), &Written, NULL);
    CloseHandle(hFile);
    return bOk;
}

static void
test_console_file_reading(void)
{
    WCHAR szDir[MAX_PATH], szFile[MAX_PATH];
    IXMLDOMDocument *pDocument;
    HRESULT hr;

    GetTempPathW(_countof(szDir), szDir);

    hr = CreateHardenedDom(NULL);
    ok(hr == E_POINTER, "no output pointer: 0x%lx\n", hr);

    wcscpy(szFile, szDir);
    wcscat(szFile, L"mmchost1.msc");

    ok(write_file(szFile, "<?xml version=\"1.0\"?><MMC_ConsoleFile ConsoleVersion=\"3.0\"><A x=\"1\"/></MMC_ConsoleFile>"), "write\n");
    pDocument = NULL;
    hr = LoadHardenedDom(szFile, &pDocument);
    ok(hr == S_OK && pDocument != NULL, "a plain console file loads: 0x%lx\n", hr);
    if (pDocument)
        pDocument->Release();

    /* a DTD is refused, even a harmless one */
    ok(write_file(szFile, "<?xml version=\"1.0\"?><!DOCTYPE a [<!ENTITY e \"x\">]><a>&e;</a>"), "write\n");
    pDocument = NULL;
    hr = LoadHardenedDom(szFile, &pDocument);
    ok(FAILED(hr) && pDocument == NULL, "a DTD is refused: 0x%lx\n", hr);
    if (pDocument)
        pDocument->Release();

    /* an external entity is refused and nothing is read from the file it names */
    ok(write_file(szFile, "<?xml version=\"1.0\"?><!DOCTYPE a [<!ENTITY e SYSTEM \"file:///c:/windows/win.ini\">]><a>&e;</a>"), "write\n");
    pDocument = NULL;
    hr = LoadHardenedDom(szFile, &pDocument);
    ok(FAILED(hr) && pDocument == NULL, "an external entity is refused: 0x%lx\n", hr);
    if (pDocument)
        pDocument->Release();

    /* a document that is not XML */
    ok(write_file(szFile, "this is not xml"), "write\n");
    pDocument = NULL;
    hr = LoadHardenedDom(szFile, &pDocument);
    ok(FAILED(hr) && pDocument == NULL, "text is refused: 0x%lx\n", hr);
    if (pDocument)
        pDocument->Release();

    /* a file that does not exist */
    DeleteFileW(szFile);
    hr = LoadHardenedDom(szFile, &pDocument);
    ok(FAILED(hr), "a missing file fails: 0x%lx\n", hr);

    /* a file over the size limit is not read at all */
    HANDLE hFile = CreateFileW(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE)
    {
        LARGE_INTEGER Size;
        Size.QuadPart = (LONGLONG)MMC_MAX_FILE_BYTES + 1;
        if (SetFilePointerEx(hFile, Size, NULL, FILE_BEGIN) && SetEndOfFile(hFile))
        {
            CloseHandle(hFile);
            hr = CheckConsoleFileSize(szFile);
            ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), "too large: 0x%lx\n", hr);
            hr = LoadHardenedDom(szFile, &pDocument);
            ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE), "too large is refused: 0x%lx\n", hr);
        }
        else
        {
            CloseHandle(hFile);
            skip("cannot make a large file\n");
        }
        DeleteFileW(szFile);
    }
}

static BOOL
register_snapin_key(const CLSID &Clsid, BOOL bStandAlone)
{
    WCHAR szGuid[64], szPath[200];
    HKEY hKey;

    StringFromGUID2(Clsid, szGuid, _countof(szGuid));
    wcscpy(szPath, g_SnapInsKey);
    wcscat(szPath, szGuid);
    if (bStandAlone)
        wcscat(szPath, L"\\StandAlone");

    LONG Ret = RegCreateKeyExW(HKEY_LOCAL_MACHINE, szPath, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL);
    if (Ret != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

static void
unregister_snapin_key(const CLSID &Clsid)
{
    WCHAR szGuid[64], szPath[200];

    StringFromGUID2(Clsid, szGuid, _countof(szGuid));
    wcscpy(szPath, g_SnapInsKey);
    wcscat(szPath, szGuid);

    HKEY hKey;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, szPath, 0, KEY_ALL_ACCESS, &hKey) == ERROR_SUCCESS)
    {
        RegDeleteKeyW(hKey, L"StandAlone");
        RegCloseKey(hKey);
    }
    RegDeleteKeyW(HKEY_LOCAL_MACHINE, szPath);
}

/* A tree with the snap-in loaded, initialized, one static node, as the console builds it */
struct SNAPIN_SETUP
{
    CTestHost Host;
    CScopeTree Tree;
    CSnapinInstance *pInstance;
    CScopeNode *pRoot;
    LONG_PTR RootHandle;

    SNAPIN_SETUP() : Tree(&Host), pInstance(NULL), pRoot(NULL), RootHandle(0) { }
    ~SNAPIN_SETUP() { delete pInstance; }

    HRESULT Create(PCWSTR pszName = L"Root")
    {
        HRESULT hr = CSnapinInstance::Create(CLSID_HostTestSnapin, &Tree, &pInstance);
        if (FAILED(hr))
            return hr;
        hr = Tree.CreateStaticNode(pInstance, NULL, pszName, 0, 0, &pRoot);
        if (FAILED(hr))
            return hr;
        RootHandle = pRoot->Handle;
        pInstance->SetStaticNode(RootHandle);
        return pInstance->Initialize();
    }
};

static void
test_clsid_rule(void)
{
    CTestHost Host;
    CScopeTree Tree(&Host);
    CSnapinInstance *pInstance = (CSnapinInstance *)0x1;
    HRESULT hr;

    ResetHostTest();

    ok(CSnapinInstance::IsRegisteredSnapin(CLSID_HostTestSnapin), "the registered snap-in is known\n");
    ok(!CSnapinInstance::IsRegisteredSnapin(CLSID_HostTestUnregistered), "a COM class that is no snap-in is not\n");
    ok(!CSnapinInstance::IsRegisteredSnapin(CLSID_HostTestNoStandAlone), "a snap-in key without StandAlone is not\n");

    /* a console file can name any class: it is never created */
    hr = CSnapinInstance::Create(CLSID_HostTestUnregistered, &Tree, &pInstance);
    ok(hr == REGDB_E_CLASSNOTREG, "unregistered class: 0x%lx\n", hr);
    ok(pInstance == NULL, "no instance\n");
    hr = CSnapinInstance::Create(CLSID_HostTestNoStandAlone, &Tree, &pInstance);
    ok(hr == REGDB_E_CLASSNOTREG, "no StandAlone: 0x%lx\n", hr);
    ok(g_Test.FactoryCalls == 0, "the class factory was never asked: %d\n", g_Test.FactoryCalls);

    hr = CSnapinInstance::Create(CLSID_NULL, &Tree, &pInstance);
    ok(hr == REGDB_E_CLASSNOTREG, "CLSID_NULL: 0x%lx\n", hr);
    ok(CSnapinInstance::Create(CLSID_HostTestSnapin, &Tree, NULL) == E_POINTER, "NULL output\n");
    ok(CSnapinInstance::Create(CLSID_HostTestSnapin, NULL, &pInstance) == E_INVALIDARG, "NULL tree\n");

    hr = CSnapinInstance::Create(CLSID_HostTestSnapin, &Tree, &pInstance);
    ok(hr == S_OK && pInstance != NULL, "the registered snap-in is created: 0x%lx\n", hr);
    ok(g_Test.FactoryCalls == 1, "factory calls: %d\n", g_Test.FactoryCalls);
    delete pInstance;
    ResetHostTest();
}

static void
walk_names(CScopeTree &Tree, CScopeNode *pParent, CAtlStringW &Out)
{
    Out.Empty();
    for (CScopeNode *p = pParent->FirstChild; p; p = p->Next)
    {
        CAtlStringW Name;
        Tree.GetDisplayName(p, Name);
        if (!Out.IsEmpty())
            Out += L"|";
        Out += Name;
    }
}

static void
test_scope_items(void)
{
    SNAPIN_SETUP S;
    CAtlStringW Names;
    HRESULT hr;
    SCOPEDATAITEM Item;

    ResetHostTest();

    hr = S.Create();
    ok(hr == S_OK, "create and initialize: 0x%lx\n", hr);
    if (hr != S_OK)
        return;

    ok(LogContains("CD.Initialize"), "the snap-in was initialized\n");
    ok(g_Test.NameSpace[0] && g_Test.Console[0], "the snap-in got both console interfaces\n");
    ok(S.pRoot->Cookie == 0, "the cookie of a static node is 0\n");

    hr = S.pInstance->LoadState(NULL, 0);
    ok(hr == S_OK, "load without data: 0x%lx\n", hr);
    ok(LogContains("CD.InitNew"), "InitNew was called\n");

    hr = S.pInstance->Expand(S.RootHandle);
    ok(hr == S_OK, "expand: 0x%lx\n", hr);
    ok(LogCount("N:EXPAND;") == 1, "MMCN_EXPAND was sent once\n");
    ok(LogContains("N:EXPAND-STATIC"), "the data object of the static node has cookie 0\n");
    ok(S.Host.Inserted == 1 + 3, "the host saw 4 insertions: %d\n", S.Host.Inserted);

    walk_names(S.Tree, S.pRoot, Names);
    ok(wcscmp(Names.GetString(), L"Child A|Child B|Callback name") == 0, "children: %ls\n", Names.GetString());

    /* once per node */
    hr = S.pInstance->Expand(S.RootHandle);
    ok(hr == S_OK && LogCount("N:EXPAND;") == 1, "a second expand sends nothing\n");

    /* the handles are what the snap-in got back */
    CScopeNode *pA = S.Tree.Find((LONG_PTR)g_Test.Children[0]);
    ok(pA != NULL && pA->Cookie == 101 && pA->Parent == S.pRoot, "child A is found by its handle\n");

    /* read back */
    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_PARAM | SDI_CHILDREN | SDI_STATE;
    Item.ID = g_Test.Children[0];
    hr = g_Test.NameSpace[0]->GetItem(&Item);
    ok(hr == S_OK && Item.lParam == 101 && Item.cChildren == 0, "GetItem: 0x%lx lParam %ld\n", hr, (long)Item.lParam);

    /* rename */
    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR;
    Item.ID = g_Test.Children[0];
    Item.displayname = (LPOLESTR)L"Renamed";
    hr = g_Test.NameSpace[0]->SetItem(&Item);
    ok(hr == S_OK, "SetItem: 0x%lx\n", hr);
    ok(S.Host.Changed == 1, "the host was told: %d\n", S.Host.Changed);
    walk_names(S.Tree, S.pRoot, Names);
    ok(wcscmp(Names.GetString(), L"Renamed|Child B|Callback name") == 0, "renamed: %ls\n", Names.GetString());

    /* family */
    HSCOPEITEM hItem = 0;
    MMC_COOKIE Cookie = 7;
    hr = g_Test.NameSpace[0]->GetChildItem((HSCOPEITEM)S.RootHandle, &hItem, &Cookie);
    ok(hr == S_OK && hItem == g_Test.Children[0] && Cookie == 101, "first child: 0x%lx\n", hr);
    hr = g_Test.NameSpace[0]->GetNextItem(hItem, &hItem, &Cookie);
    ok(hr == S_OK && hItem == g_Test.Children[1] && Cookie == 102, "next: 0x%lx\n", hr);
    hr = g_Test.NameSpace[0]->GetParentItem(hItem, &hItem, &Cookie);
    ok(hr == S_OK && hItem == (HSCOPEITEM)S.RootHandle && Cookie == 0, "parent: 0x%lx\n", hr);
    hr = g_Test.NameSpace[0]->GetNextItem(g_Test.Children[2], &hItem, &Cookie);
    ok(hr == S_OK && hItem == 0 && Cookie == 0, "no next after the last: 0x%lx\n", hr);

    /* order: first, next, previous */
    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR | SDI_FIRST;
    Item.relativeID = (HSCOPEITEM)S.RootHandle;
    Item.displayname = (LPOLESTR)L"First";
    ok(g_Test.NameSpace[0]->InsertItem(&Item) == S_OK, "insert first\n");

    /* SDI_NEXT: relativeID is the next sibling, the new item goes before it. SDI_PREVIOUS: it goes after. */
    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR | SDI_NEXT;
    Item.relativeID = g_Test.Children[1];
    Item.displayname = (LPOLESTR)L"BeforeB";
    ok(g_Test.NameSpace[0]->InsertItem(&Item) == S_OK, "insert with next\n");

    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR | SDI_PREVIOUS;
    Item.relativeID = g_Test.Children[1];
    Item.displayname = (LPOLESTR)L"AfterB";
    ok(g_Test.NameSpace[0]->InsertItem(&Item) == S_OK, "insert with previous\n");

    walk_names(S.Tree, S.pRoot, Names);
    ok(wcscmp(Names.GetString(), L"First|Renamed|BeforeB|Child B|AfterB|Callback name") == 0, "order: %ls\n", Names.GetString());

    /* delete one: the handle is stale afterwards */
    int DeletingBefore = S.Host.Deleting;
    hr = g_Test.NameSpace[0]->DeleteItem(g_Test.Children[1], TRUE);
    ok(hr == S_OK, "delete: 0x%lx\n", hr);
    ok(S.Host.Deleting == DeletingBefore + 1, "the host was told\n");
    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_PARAM;
    Item.ID = g_Test.Children[1];
    ok(g_Test.NameSpace[0]->GetItem(&Item) == E_INVALIDARG, "a deleted item is a stale handle\n");
    ok(g_Test.NameSpace[0]->DeleteItem(g_Test.Children[1], TRUE) == E_INVALIDARG, "deleted twice\n");

    /* the static node belongs to the console */
    ok(g_Test.NameSpace[0]->DeleteItem((HSCOPEITEM)S.RootHandle, TRUE) == E_INVALIDARG, "the snap-in cannot delete its static node\n");

    /* children only */
    HSCOPEITEM hNode = g_Test.Children[0];
    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR;
    Item.relativeID = hNode;
    Item.displayname = (LPOLESTR)L"Grandchild";
    ok(g_Test.NameSpace[0]->InsertItem(&Item) == S_OK, "insert a grandchild\n");
    ULONG CountBefore = S.Tree.Count();
    ok(g_Test.NameSpace[0]->DeleteItem(hNode, FALSE) == S_OK, "delete the children of an item\n");
    ok(S.Tree.Count() == CountBefore - 1, "the grandchild went and the item stayed\n");
    ok(S.Tree.Find((LONG_PTR)hNode) != NULL, "the item is still there\n");

    ok(g_Test.NameSpace[0]->DeleteItem((HSCOPEITEM)S.RootHandle, FALSE) == S_OK, "delete all items of the snap-in\n");
    ok(S.Tree.Count() == 1, "only the static node is left: %lu\n", S.Tree.Count());

    /* children are announced before their parent */
    S.Host.Reset();
    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR;
    Item.relativeID = (HSCOPEITEM)S.RootHandle;
    Item.displayname = (LPOLESTR)L"P";
    g_Test.NameSpace[0]->InsertItem(&Item);
    Item.relativeID = Item.ID;
    Item.displayname = (LPOLESTR)L"Q";
    g_Test.NameSpace[0]->InsertItem(&Item);
    ok(S.Host.Inserted == 2, "two inserted\n");
}

static void
test_scope_validation(void)
{
    SNAPIN_SETUP S;
    SCOPEDATAITEM Item;
    HSCOPEITEM hItem;
    MMC_COOKIE Cookie;
    HRESULT hr;

    ResetHostTest();

    if (S.Create() != S_OK)
    {
        ok(0, "setup\n");
        return;
    }

    IConsoleNameSpace2 *pNs = g_Test.NameSpace[0];
    HSCOPEITEM hRoot = (HSCOPEITEM)S.RootHandle;

    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR;
    Item.displayname = (LPOLESTR)L"X";
    Item.relativeID = hRoot;

    ok(pNs->InsertItem(NULL) == E_POINTER, "InsertItem(NULL)\n");
    ok(pNs->SetItem(NULL) == E_POINTER, "SetItem(NULL)\n");
    ok(pNs->GetItem(NULL) == E_POINTER, "GetItem(NULL)\n");
    ok(pNs->GetChildItem(hRoot, NULL, &Cookie) == E_POINTER, "GetChildItem NULL item\n");
    ok(pNs->GetChildItem(hRoot, &hItem, NULL) == E_POINTER, "GetChildItem NULL cookie\n");
    ok(pNs->GetNextItem(hRoot, NULL, &Cookie) == E_POINTER, "GetNextItem NULL\n");
    ok(pNs->GetParentItem(hRoot, &hItem, NULL) == E_POINTER, "GetParentItem NULL\n");
    ok(pNs->AddExtension(hRoot, NULL) == E_POINTER, "AddExtension NULL\n");
    ok(pNs->AddExtension(hRoot, (LPCLSID)&CLSID_NULL) == E_NOTIMPL, "AddExtension is not supported yet\n");

    /* masks */
    Item.mask = 0xFFFFFFFF;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "all mask bits\n");
    Item.mask = SDI_STR | SDI_FIRST | SDI_NEXT;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "two positions\n");
    Item.mask = SDI_STR | SDI_PREVIOUS | SDI_NEXT | SDI_FIRST;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "three positions\n");
    Item.mask = 0x80000000;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "a bit that means nothing\n");

    /* images */
    Item.mask = SDI_STR | SDI_IMAGE;
    Item.nImage = -5;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "negative image\n");
    Item.nImage = 5000;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "image beyond the limit\n");
    Item.mask = SDI_STR | SDI_IMAGE | SDI_OPENIMAGE;
    Item.nImage = 1;
    Item.nOpenImage = 99999;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "open image beyond the limit\n");

    /* handles */
    Item.mask = SDI_STR;
    Item.relativeID = 0;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "relative id 0\n");
    Item.relativeID = (HSCOPEITEM)(LONG_PTR)0xDEADBEEF;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "forged relative id\n");
    Item.relativeID = hRoot;
    Item.mask = SDI_STR | SDI_NEXT;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "next to the static node: it has no sibling of the snap-in\n");
    Item.mask = SDI_STR | SDI_PREVIOUS;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "previous to the static node\n");

    /* SetItem keeps its hands off the static cookie and takes no position bits */
    Item.mask = SDI_PARAM;
    Item.ID = hRoot;
    Item.lParam = 99;
    ok(pNs->SetItem(&Item) == S_OK && S.pRoot->Cookie == 0, "the cookie of a static node stays 0\n");
    Item.mask = SDI_STR | SDI_FIRST;
    ok(pNs->SetItem(&Item) == E_INVALIDARG, "SetItem with a position\n");

    /* nothing was added by all of this */
    ok(S.Tree.Count() == 1, "no item was added: %lu\n", S.Tree.Count());

    /* random handles: all refused, none crashes */
    ULONG Seed = 42;
    BOOL bAllRefused = TRUE;
    for (int i = 0; i < 20000; i++)
    {
        LONG_PTR v;
        Seed = Seed * 1103515245 + 12345;
        v = (LONG_PTR)Seed;
        Seed = Seed * 1103515245 + 12345;
#ifdef _WIN64
        v = (v << 32) | Seed;
        v |= (LONG_PTR)1 << 31;     /* never a value the table gives out */
#else
        v |= 0x80000000;
#endif
        memset(&Item, 0, sizeof(Item));
        Item.mask = SDI_PARAM;
        Item.ID = (HSCOPEITEM)v;
        Item.relativeID = (HSCOPEITEM)v;
        if (pNs->GetItem(&Item) != E_INVALIDARG || pNs->SetItem(&Item) != E_INVALIDARG ||
            pNs->DeleteItem((HSCOPEITEM)v, TRUE) != E_INVALIDARG || pNs->InsertItem(&Item) != E_INVALIDARG ||
            pNs->GetChildItem((HSCOPEITEM)v, &hItem, &Cookie) != E_INVALIDARG)
            bAllRefused = FALSE;
        if (g_Test.Console[0]->SelectScopeItem((HSCOPEITEM)v) != E_INVALIDARG ||
            g_Test.Console[0]->Expand((HSCOPEITEM)v, TRUE) != E_INVALIDARG ||
            g_Test.Console[0]->NewWindow((HSCOPEITEM)v, 0) != E_INVALIDARG ||
            pNs->Expand((HSCOPEITEM)v) != E_INVALIDARG)
            bAllRefused = FALSE;
    }
    ok(bAllRefused, "20000 forged handles were refused by every call\n");
    ok(S.Tree.Count() == 1, "and nothing changed\n");

    /* the depth of the tree is limited */
    HSCOPEITEM hParent = hRoot;
    int Depth = 0;
    for (int i = 0; i < MMC_MAX_SCOPE_DEPTH + 10; i++)
    {
        memset(&Item, 0, sizeof(Item));
        Item.mask = SDI_STR;
        Item.displayname = (LPOLESTR)L"d";
        Item.relativeID = hParent;
        hr = pNs->InsertItem(&Item);
        if (hr != S_OK)
        {
            ok(hr == E_INVALIDARG, "too deep: 0x%lx\n", hr);
            break;
        }
        hParent = Item.ID;
        Depth++;
    }
    ok(Depth == MMC_MAX_SCOPE_DEPTH - 1, "depth reached: %d\n", Depth);
    ok(pNs->DeleteItem(hRoot, FALSE) == S_OK && S.Tree.Count() == 1, "the chain is deleted from the top\n");

    /* the number of items is limited */
    int Inserted = 0;
    for (;;)
    {
        memset(&Item, 0, sizeof(Item));
        Item.mask = SDI_STR;
        Item.displayname = (LPOLESTR)L"n";
        Item.relativeID = hRoot;
        hr = pNs->InsertItem(&Item);
        if (hr != S_OK)
            break;
        Inserted++;
        if (Inserted > MMC_MAX_SCOPE_ITEMS)
            break;
    }
    ok(hr == E_OUTOFMEMORY && S.Tree.Count() == MMC_MAX_SCOPE_ITEMS, "the table is full: 0x%lx, %lu items\n", hr, S.Tree.Count());
    ok(pNs->DeleteItem(hRoot, FALSE) == S_OK && S.Tree.Count() == 1, "and emptied\n");

    /* the same call that failed works again */
    Item.relativeID = hRoot;
    ok(pNs->InsertItem(&Item) == S_OK, "insert after the table was full\n");
}

/* Two snap-ins in one tree: neither can see or change the items of the other */
static void
test_ownership(void)
{
    SNAPIN_SETUP S;
    CSnapinInstance *pOther = NULL;
    CScopeNode *pOtherRoot = NULL;
    SCOPEDATAITEM Item;
    HSCOPEITEM hItem;
    MMC_COOKIE Cookie;

    ResetHostTest();
    if (S.Create() != S_OK)
    {
        ok(0, "setup\n");
        return;
    }
    S.pInstance->LoadState(NULL, 0);
    S.pInstance->Expand(S.RootHandle);

    ok(CSnapinInstance::Create(CLSID_HostTestSnapin, &S.Tree, &pOther) == S_OK, "second snap-in\n");
    ok(S.Tree.CreateStaticNode(pOther, S.pRoot, L"Other", 0, 0, &pOtherRoot) == S_OK, "its static node below the first\n");
    pOther->SetStaticNode(pOtherRoot->Handle);
    ok(pOther->Initialize() == S_OK, "initialize\n");

    IConsoleNameSpace2 *pNs = g_Test.NameSpace[0];
    IConsoleNameSpace2 *pNsOther = g_Test.NameSpace[1];
    HSCOPEITEM hRoot = (HSCOPEITEM)S.RootHandle;
    HSCOPEITEM hOtherRoot = (HSCOPEITEM)pOtherRoot->Handle;
    HSCOPEITEM hChild = g_Test.Children[0];

    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR;
    Item.displayname = (LPOLESTR)L"X";
    Item.relativeID = hOtherRoot;
    ok(pNs->InsertItem(&Item) == E_INVALIDARG, "insert below the node of another snap-in\n");
    Item.ID = hOtherRoot;
    ok(pNs->SetItem(&Item) == E_INVALIDARG, "SetItem on the node of another snap-in\n");
    ok(pNs->GetItem(&Item) == E_INVALIDARG, "GetItem on the node of another snap-in\n");
    ok(pNs->DeleteItem(hOtherRoot, FALSE) == E_INVALIDARG, "DeleteItem on the node of another snap-in\n");
    ok(pNs->GetChildItem(hOtherRoot, &hItem, &Cookie) == E_INVALIDARG, "GetChildItem of another snap-in\n");
    ok(pNs->GetParentItem(hOtherRoot, &hItem, &Cookie) == E_INVALIDARG, "GetParentItem of another snap-in\n");
    ok(g_Test.Console[0]->SelectScopeItem(hOtherRoot) == E_INVALIDARG, "SelectScopeItem of another snap-in\n");
    ok(g_Test.Console[0]->Expand(hOtherRoot, TRUE) == E_INVALIDARG, "Expand of another snap-in\n");
    ok(pNsOther->GetParentItem(hChild, &hItem, &Cookie) == E_INVALIDARG, "and the other way round\n");
    ok(pNsOther->DeleteItem(hChild, TRUE) == E_INVALIDARG, "delete an item of the first\n");
    ok(pNsOther->DeleteItem(hRoot, FALSE) == E_INVALIDARG, "delete the children of the first\n");

    /* the cookie of an item is private to its snap-in */
    hItem = 0;
    Cookie = 5;
    ok(pNs->GetNextItem(g_Test.Children[2], &hItem, &Cookie) == S_OK && hItem == hOtherRoot && Cookie == 0,
       "the next item belongs to another snap-in: its handle is shown, its cookie is not\n");

    /* each one has its own items */
    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR | SDI_PARAM;
    Item.displayname = (LPOLESTR)L"Mine";
    Item.lParam = 555;
    Item.relativeID = hOtherRoot;
    ok(pNsOther->InsertItem(&Item) == S_OK, "the second snap-in inserts below its own node\n");
    ok(S.Tree.Find((LONG_PTR)Item.ID)->Owner == pOther, "and owns the item\n");

    /* deleting all items of the first leaves the other's alone */
    ULONG Count = S.Tree.Count();
    ok(pNs->DeleteItem(hRoot, FALSE) == S_OK, "delete the children of the first\n");
    ok(S.Tree.Count() == Count - 3 && S.Tree.Find((LONG_PTR)Item.ID) != NULL && S.Tree.Find((LONG_PTR)hOtherRoot) != NULL,
       "only the three items of the first snap-in went\n");

    /* shutting one down takes its items and leaves the other's */
    S.pInstance->Shutdown();
    ok(S.Tree.Find((LONG_PTR)hOtherRoot) != NULL && S.Tree.Find((LONG_PTR)Item.ID) != NULL, "the other snap-in is untouched\n");
    ok(S.pRoot->Owner == NULL && pOtherRoot->Owner == pOther, "owners\n");

    delete pOther;
    ok(S.Tree.Count() == 2, "the two static nodes remain: %lu\n", S.Tree.Count());
}

static void
test_console_interface(void)
{
    SNAPIN_SETUP S;
    HRESULT hr;
    int Result;
    HWND hWnd;

    ResetHostTest();
    if (S.Create() != S_OK)
    {
        ok(0, "setup\n");
        return;
    }

    IConsole2 *pCon = g_Test.Console[0];
    HSCOPEITEM hRoot = (HSCOPEITEM)S.RootHandle;
    IUnknown *pUnk;

    /* interfaces of the object */
    ok(pCon->QueryInterface(IID_IConsoleNameSpace2, (void **)&pUnk) == S_OK, "IConsoleNameSpace2 on the console\n");
    pUnk->Release();
    ok(pCon->QueryInterface(IID_IConsole3, (void **)&pUnk) == E_NOINTERFACE && pUnk == NULL, "no IConsole3\n");
    ok(pCon->QueryInterface(IID_IConsole2, NULL) == E_POINTER, "QueryInterface NULL\n");

    hr = pCon->GetMainWindow(&hWnd);
    ok(hr == S_OK && hWnd == g_FakeWindow, "GetMainWindow: 0x%lx\n", hr);
    ok(pCon->GetMainWindow(NULL) == E_POINTER, "GetMainWindow(NULL)\n");

    Result = 0;
    hr = pCon->MessageBox(L"text", L"title", MB_OK, &Result);
    ok(hr == S_OK && Result == 77, "MessageBox: 0x%lx %d\n", hr, Result);
    ok(pCon->MessageBox(NULL, L"title", MB_OK, &Result) == E_POINTER, "MessageBox no text\n");
    ok(pCon->MessageBox(L"text", NULL, MB_OK, &Result) == E_POINTER, "MessageBox no title\n");
    ok(pCon->MessageBox(L"text", L"title", MB_OK, NULL) == E_POINTER, "MessageBox no result\n");

    ok(pCon->SetStatusText((LPOLESTR)L"status") == S_OK && S.Host.StatusTexts == 1, "SetStatusText\n");
    ok(pCon->SetStatusText(NULL) == E_POINTER, "SetStatusText(NULL)\n");

    ok(pCon->IsTaskpadViewPreferred() == S_FALSE, "task pad\n");
    ok(pCon->UpdateAllViews(NULL, 0, 0) == S_OK && S.Host.Updates == 1, "UpdateAllViews reaches the host\n");

    ok(pCon->SelectScopeItem(hRoot) == S_OK && S.Host.SelectedHandle == S.RootHandle, "SelectScopeItem\n");
    ok(pCon->Expand(hRoot, TRUE) == S_OK && S.Host.ExpandRequests == 1, "Expand(item, flag) reaches the host\n");
    ok(pCon->NewWindow(hRoot, 0) == E_NOTIMPL, "NewWindow is the host's business\n");

    /* result pane calls belong to the views */
    IUnknown *pUnknown = (IUnknown *)1;
    LPIMAGELIST pImages = (LPIMAGELIST)1;
    LPCONSOLEVERB pVerb = (LPCONSOLEVERB)1;
    ok(pCon->SetHeader(NULL) == E_NOTIMPL, "SetHeader\n");
    ok(pCon->SetToolbar(NULL) == E_NOTIMPL, "SetToolbar\n");
    ok(pCon->QueryResultView(&pUnknown) == E_NOTIMPL && pUnknown == NULL, "QueryResultView\n");
    ok(pCon->QueryResultImageList(&pImages) == E_NOTIMPL && pImages == NULL, "QueryResultImageList\n");
    ok(pCon->QueryConsoleVerb(&pVerb) == E_NOTIMPL && pVerb == NULL, "QueryConsoleVerb\n");
    ok(pCon->QueryResultView(NULL) == E_POINTER, "QueryResultView(NULL)\n");
    ok(pCon->QueryScopeImageList(NULL) == E_POINTER, "QueryScopeImageList(NULL)\n");

    /* the same image list object every time */
    LPIMAGELIST pImages2 = NULL;
    ok(pCon->QueryScopeImageList(&pImages) == S_OK && pImages == g_Test.ImageList[0], "the scope image list\n");
    ok(pCon->QueryScopeImageList(&pImages2) == S_OK && pImages2 == pImages, "the same object again\n");
    pImages->Release();
    pImages2->Release();
}

static void
test_images(void)
{
    SNAPIN_SETUP S;
    HRESULT hr;

    ResetHostTest();
    if (S.Create() != S_OK)
    {
        ok(0, "setup\n");
        return;
    }

    IImageList *pList = g_Test.ImageList[0];
    HICON hIcon = LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION);

    ok(pList != NULL, "got the scope image list\n");
    if (pList == NULL)
        return;

    ok(S.pInstance->MapImage(3) == 0, "an image that was never set maps to 0\n");

    hr = pList->ImageListSetIcon((LONG_PTR *)hIcon, 3);
    ok(hr == S_OK, "ImageListSetIcon: 0x%lx\n", hr);
    ok(S.Host.IconsAdded == 1 && S.pInstance->MapImage(3) == 10, "mapped to the console's index: %d\n", S.pInstance->MapImage(3));

    ok(pList->ImageListSetIcon(NULL, 3) == E_POINTER, "NULL icon\n");
    ok(pList->ImageListSetIcon((LONG_PTR *)(ULONG_PTR)0x1234, 3) == E_INVALIDARG, "an icon that is none\n");
    ok(pList->ImageListSetIcon((LONG_PTR *)hIcon, -1) == E_INVALIDARG, "negative index\n");
    ok(pList->ImageListSetIcon((LONG_PTR *)hIcon, 5000) == E_INVALIDARG, "index beyond the limit\n");
    ok(S.Host.IconsAdded == 1, "none of those added an icon\n");

    /* a strip of two images */
    HDC hDC = GetDC(NULL);
    HBITMAP hStrip = CreateCompatibleBitmap(hDC, 32, 16);
    HBITMAP hBad1 = CreateCompatibleBitmap(hDC, 32, 10);
    HBITMAP hBad2 = CreateCompatibleBitmap(hDC, 20, 16);
    ReleaseDC(NULL, hDC);

    hr = pList->ImageListSetStrip((LONG_PTR *)hStrip, (LONG_PTR *)hStrip, 5, RGB(255, 0, 255));
    ok(hr == S_OK, "ImageListSetStrip: 0x%lx\n", hr);
    ok(S.Host.IconsAdded == 3 && S.pInstance->MapImage(5) == 11 && S.pInstance->MapImage(6) == 12, "two images were added\n");
    ok(pList->ImageListSetStrip((LONG_PTR *)hBad1, NULL, 0, 0) == E_INVALIDARG, "wrong height\n");
    ok(pList->ImageListSetStrip((LONG_PTR *)hBad2, NULL, 0, 0) == E_INVALIDARG, "width not a multiple of 16\n");
    ok(pList->ImageListSetStrip((LONG_PTR *)(ULONG_PTR)0x1234, NULL, 0, 0) == E_INVALIDARG, "not a bitmap\n");
    ok(pList->ImageListSetStrip(NULL, NULL, 0, 0) == E_POINTER, "NULL bitmap\n");
    ok(pList->ImageListSetStrip((LONG_PTR *)hStrip, NULL, 4095, 0) == E_INVALIDARG, "strip over the end of the list\n");
    ok(S.Host.IconsAdded == 3, "none of those added an icon\n");

    DeleteObject(hStrip);
    DeleteObject(hBad1);
    DeleteObject(hBad2);

    /* names and images that the snap-in gives on request */
    S.pInstance->LoadState(NULL, 0);
    S.pInstance->Expand(S.RootHandle);
    CScopeNode *pCallback = S.Tree.Find((LONG_PTR)g_Test.Children[2]);
    ok(pCallback != NULL && pCallback->NameIsCallback, "the third child has a callback name\n");
    if (pCallback)
    {
        CAtlStringW Name;
        S.Tree.GetDisplayName(pCallback, Name);
        ok(wcscmp(Name.GetString(), L"Callback name") == 0 && LogContains("CD.GetDisplayInfo:str"), "name from the snap-in\n");
        ok(S.Tree.GetImageIndex(pCallback, FALSE) == 10, "image 3 of the snap-in is console image 10: %d\n", S.Tree.GetImageIndex(pCallback, FALSE));
        ok(S.Tree.GetImageIndex(pCallback, TRUE) == 0, "open image 4 was never set: %d\n", S.Tree.GetImageIndex(pCallback, TRUE));
    }
}

static void
test_expand_rules(void)
{
    SNAPIN_SETUP S;
    HRESULT hr;

    ResetHostTest();
    g_Test.ReExpandInside = TRUE;
    if (S.Create() != S_OK)
    {
        ok(0, "setup\n");
        return;
    }
    S.pInstance->LoadState(NULL, 0);

    /* a snap-in that expands the node from inside MMCN_EXPAND does not get a second notification */
    hr = S.pInstance->Expand(S.RootHandle);
    ok(hr == S_OK, "expand: 0x%lx\n", hr);
    ok(LogCount("N:EXPAND;") == 1, "one MMCN_EXPAND: %d\n", LogCount("N:EXPAND;"));

    ok(S.pInstance->Expand(0x7FFF0001) == E_INVALIDARG, "expand of a stale handle\n");
    ok(S.pInstance->Expand(0) == E_INVALIDARG, "expand of 0\n");

    /* removing the children sends MMCN_REMOVE_CHILDREN, takes what is left and allows another expand */
    hr = S.pInstance->RemoveChildren(S.RootHandle);
    ok(hr == S_OK, "remove children: 0x%lx\n", hr);
    ok(LogContains("N:REMOVE_CHILDREN"), "the snap-in was told\n");
    ok(S.pRoot->FirstChild == NULL && S.Tree.Count() == 1, "the children are gone\n");
    g_Test.ReExpandInside = FALSE;
    hr = S.pInstance->Expand(S.RootHandle);
    ok(hr == S_OK && LogCount("N:EXPAND;") == 2, "expanded again: 0x%lx %d\n", hr, LogCount("N:EXPAND;"));
    ok(S.pRoot->FirstChild != NULL, "with children\n");

    ok(S.pInstance->RemoveChildren(0x7FFF0001) == E_INVALIDARG, "remove children of a stale handle\n");
}

static void
test_persistence(void)
{
    CByteBuf Bytes;
    HRESULT hr;

    ResetHostTest();
    {
        SNAPIN_SETUP S;
        if (S.Create() != S_OK)
        {
            ok(0, "setup\n");
            return;
        }

        /* nothing saved: InitNew, then the snap-in changes and is saved */
        ok(S.pInstance->LoadState(NULL, 0) == S_OK && LogContains("CD.InitNew"), "InitNew\n");
        strcpy(g_Test.Data, "hello");
        g_Test.Dirty = TRUE;
        hr = S.pInstance->SaveState(Bytes);
        ok(hr == S_OK && Bytes.Size() == 5 && memcmp(Bytes.Data(), "hello", 5) == 0, "saved: 0x%lx %lu bytes\n", hr, (ULONG)Bytes.Size());
        ok(LogCount("CD.Save") == 1, "the snap-in was asked to save\n");

        /* no data and not dirty: it is saved all the same, there is nothing to keep */
        g_Test.Dirty = FALSE;
        strcpy(g_Test.Data, "again");
        hr = S.pInstance->SaveState(Bytes);
        ok(hr == S_OK && Bytes.Size() == 5 && memcmp(Bytes.Data(), "again", 5) == 0, "saved without a cache\n");
    }

    ResetHostTest();
    {
        SNAPIN_SETUP S;
        ok(S.Create() == S_OK, "setup\n");

        /* data given: the snap-in loads it */
        hr = S.pInstance->LoadState((const BYTE *)"stored", 6);
        ok(hr == S_OK, "load: 0x%lx\n", hr);
        ok(LogContains("CD.Load") && !LogContains("CD.InitNew"), "Load, not InitNew\n");
        ok(strcmp(g_Test.LoadedData, "stored") == 0, "the snap-in read: %s\n", g_Test.LoadedData);

        /* not dirty: the bytes it was given come back, the snap-in is not asked */
        strcpy(g_Test.Data, "changed behind the back");
        g_Test.Dirty = FALSE;
        hr = S.pInstance->SaveState(Bytes);
        ok(hr == S_OK && Bytes.Size() == 6 && memcmp(Bytes.Data(), "stored", 6) == 0, "kept bytes: 0x%lx\n", hr);
        ok(!LogContains("CD.Save"), "not asked to save\n");

        /* dirty: saved again */
        g_Test.Dirty = TRUE;
        hr = S.pInstance->SaveState(Bytes);
        ok(hr == S_OK && Bytes.Size() == strlen("changed behind the back"), "dirty: saved again\n");
        ok(LogContains("CD.Save"), "asked to save\n");

        /* limits */
        ok(S.pInstance->LoadState((const BYTE *)"x", MMC_MAX_PERSIST_BYTES + 1) == E_INVALIDARG, "too many bytes to load\n");
        ok(S.pInstance->LoadState(NULL, 5) == E_POINTER, "bytes promised but no pointer\n");

        g_Test.SaveHuge = TRUE;
        g_Test.Dirty = TRUE;
        hr = S.pInstance->SaveState(Bytes);
        ok(hr == HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE) && Bytes.Size() == 0, "a snap-in that saves too much: 0x%lx\n", hr);
        g_Test.SaveHuge = FALSE;
    }

    /* a snap-in that persists through IPersistStorage */
    ResetHostTest();
    g_Test.PersistMode = 2;
    {
        SNAPIN_SETUP S;
        ok(S.Create() == S_OK, "setup\n");

        ok(S.pInstance->LoadState(NULL, 0) == S_OK && LogContains("CD.InitNewStorage"), "InitNew on a storage\n");
        strcpy(g_Test.Data, "in a storage");
        g_Test.Dirty = TRUE;
        hr = S.pInstance->SaveState(Bytes);
        ok(hr == S_OK && Bytes.Size() > 0, "saved a storage: 0x%lx %lu bytes\n", hr, (ULONG)Bytes.Size());
        ok(LogContains("CD.SaveStorage"), "IPersistStorage::Save\n");

        CByteBuf Copy;
        ok(Copy.Assign(Bytes), "copy\n");

        SNAPIN_SETUP T;
        ok(T.Create() == S_OK, "setup 2\n");
        g_Test.LoadedData[0] = 0;
        hr = T.pInstance->LoadState(Copy.Data(), Copy.Size());
        ok(hr == S_OK, "load a storage: 0x%lx\n", hr);
        ok(strcmp(g_Test.LoadedData, "in a storage") == 0, "round trip: %s\n", g_Test.LoadedData);
    }

    /* a snap-in with no persistence */
    ResetHostTest();
    g_Test.PersistMode = 3;
    {
        SNAPIN_SETUP S;
        ok(S.Create() == S_OK, "setup\n");
        ok(S.pInstance->LoadState(NULL, 0) == S_FALSE, "nothing to load\n");
        hr = S.pInstance->SaveState(Bytes);
        ok(hr == S_FALSE && Bytes.Size() == 0, "nothing to save: 0x%lx\n", hr);
    }
    ResetHostTest();
}

static void
test_shutdown_order(void)
{
    ResetHostTest();
    g_Test.KeepConsole = TRUE;

    CTestHost Host;
    CScopeTree Tree(&Host);
    CSnapinInstance *pInstance = NULL;
    CScopeNode *pRoot = NULL;
    SCOPEDATAITEM Item;

    ok(CSnapinInstance::Create(CLSID_HostTestSnapin, &Tree, &pInstance) == S_OK, "create\n");
    ok(Tree.CreateStaticNode(pInstance, NULL, L"Root", 0, 0, &pRoot) == S_OK, "static node\n");
    pInstance->SetStaticNode(pRoot->Handle);
    ok(pInstance->Initialize() == S_OK, "initialize\n");
    pInstance->LoadState(NULL, 0);
    pInstance->Expand(pRoot->Handle);
    ok(Tree.Count() == 4, "root and three children\n");

    IComponent *pComponent = CreateHostTestComponent();
    ok(pInstance->AddComponent(pComponent) == S_OK, "AddComponent\n");
    ok(pInstance->AddComponent(NULL) == E_POINTER, "AddComponent(NULL)\n");
    pComponent->Release();      /* the instance holds it now */

    IConsole2 *pCon = g_Test.Console[0];
    IConsoleNameSpace2 *pNs = g_Test.NameSpace[0];
    IImageList *pList = g_Test.ImageList[0];
    HSCOPEITEM hChild = g_Test.Children[0];

    Log("--shutdown");
    pInstance->Shutdown();
    pInstance->Shutdown();      /* twice is harmless */

    const char *Pos = strstr(g_Test.Log, "--shutdown");
    ok(strstr(Pos, "C.Destroy;C.Dtor;CD.Destroy;CD.Dtor") != NULL, "release order: %s\n", Pos ? Pos : "(none)");

    ok(Tree.Count() == 1, "only the static node is left: %lu\n", Tree.Count());
    ok(pRoot->Owner == NULL, "and it has no owner\n");
    ok(Host.Deleting == 3, "the children were announced: %d\n", Host.Deleting);

    /* the pointers the snap-in kept answer E_UNEXPECTED and reach nothing */
    memset(&Item, 0, sizeof(Item));
    Item.mask = SDI_STR;
    Item.displayname = (LPOLESTR)L"late";
    Item.relativeID = (HSCOPEITEM)pRoot->Handle;
    ok(pNs->InsertItem(&Item) == E_UNEXPECTED, "InsertItem after shutdown\n");
    ok(pNs->GetItem(&Item) == E_UNEXPECTED, "GetItem after shutdown\n");
    ok(pNs->SetItem(&Item) == E_UNEXPECTED, "SetItem after shutdown\n");
    ok(pNs->DeleteItem(hChild, TRUE) == E_UNEXPECTED, "DeleteItem after shutdown\n");
    ok(pNs->Expand((HSCOPEITEM)pRoot->Handle) == E_UNEXPECTED, "Expand after shutdown\n");
    HSCOPEITEM hItem;
    MMC_COOKIE Cookie;
    ok(pNs->GetChildItem((HSCOPEITEM)pRoot->Handle, &hItem, &Cookie) == E_UNEXPECTED, "GetChildItem after shutdown\n");
    HWND hWnd;
    ok(pCon->GetMainWindow(&hWnd) == E_UNEXPECTED, "GetMainWindow after shutdown\n");
    ok(pCon->SetStatusText((LPOLESTR)L"x") == E_UNEXPECTED, "SetStatusText after shutdown\n");
    ok(pCon->SelectScopeItem((HSCOPEITEM)pRoot->Handle) == E_UNEXPECTED, "SelectScopeItem after shutdown\n");
    LPIMAGELIST pImages;
    ok(pCon->QueryScopeImageList(&pImages) == E_UNEXPECTED, "QueryScopeImageList after shutdown\n");
    ok(pList->ImageListSetIcon((LONG_PTR *)LoadIconW(NULL, (LPCWSTR)IDI_APPLICATION), 1) == E_UNEXPECTED, "image list after shutdown\n");
    ok(Host.Inserted == 4 && Tree.Count() == 1, "nothing reached the host\n");

    /* the instance itself says no too */
    ok(pInstance->Expand(pRoot->Handle) == E_UNEXPECTED || pInstance->Expand(pRoot->Handle) == S_FALSE ||
       pInstance->Expand(pRoot->Handle) == S_OK, "expand after shutdown does not crash\n");
    CByteBuf Bytes;
    ok(pInstance->SaveState(Bytes) == E_UNEXPECTED, "SaveState after shutdown\n");
    ok(pInstance->LoadState(NULL, 0) == E_UNEXPECTED, "LoadState after shutdown\n");
    IDataObject *pData = (IDataObject *)1;
    ok(pInstance->QueryDataObject(pRoot->Handle, &pData) == E_UNEXPECTED && pData == NULL, "QueryDataObject after shutdown\n");

    delete pInstance;
    g_Test.KeepConsole = FALSE;
    ResetHostTest();    /* releases what the snap-in kept */
}

/* Two snap-ins in one tree. The static node of one is also not the other's to change. */
static void
test_failed_initialize(void)
{
    ResetHostTest();

    CTestHost Host;
    CScopeTree Tree(&Host);
    CSnapinInstance *pInstance = NULL;
    CScopeNode *pRoot = NULL;

    ok(CSnapinInstance::Create(CLSID_HostTestSnapin, &Tree, &pInstance) == S_OK, "create\n");
    ok(Tree.CreateStaticNode(pInstance, NULL, L"Root", 0, 0, &pRoot) == S_OK, "static node\n");

    /* never initialized: loading or expanding is refused, shutdown does not call Destroy */
    ok(pInstance->LoadState(NULL, 0) == E_UNEXPECTED, "LoadState before Initialize\n");
    delete pInstance;
    ok(!LogContains("CD.Destroy"), "Destroy only after Initialize\n");
    ok(LogContains("CD.Dtor"), "the snap-in object was released\n");
    ok(pRoot->Owner == NULL, "the node lost its owner\n");
    ResetHostTest();
}

/* The console program with a console file that names a snap-in: load, expand, save, close, release */
static const WCHAR g_E2eClsid[] = L"{0EECDFDE-1153-423E-9071-0DFD2D883880}";
static const WCHAR g_E2eAbout[] = L"{ECBD1753-9939-4367-A54C-899D7EF05320}";

static BOOL
set_reg_string(HKEY hRoot, PCWSTR pszKey, PCWSTR pszName, PCWSTR pszValue)
{
    HKEY hKey;
    if (RegCreateKeyExW(hRoot, pszKey, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) != ERROR_SUCCESS)
        return FALSE;
    LONG Ret = RegSetValueExW(hKey, pszName, 0, REG_SZ, (const BYTE *)pszValue, (DWORD)((wcslen(pszValue) + 1) * sizeof(WCHAR)));
    RegCloseKey(hKey);
    return Ret == ERROR_SUCCESS;
}

static void
delete_tree(HKEY hRoot, PCWSTR pszKey)
{
    WCHAR szSub[260];
    HKEY hKey;

    if (RegOpenKeyExW(hRoot, pszKey, 0, KEY_ALL_ACCESS, &hKey) != ERROR_SUCCESS)
        return;
    while (RegEnumKeyW(hKey, 0, szSub, _countof(szSub)) == ERROR_SUCCESS)
    {
        WCHAR szPath[600];
        wcscpy(szPath, pszKey);
        wcscat(szPath, L"\\");
        wcscat(szPath, szSub);
        delete_tree(hRoot, szPath);
        if (RegDeleteKeyW(hKey, szSub) != ERROR_SUCCESS)
            break;
    }
    RegCloseKey(hKey);
    RegDeleteKeyW(hRoot, pszKey);
}

static BOOL
read_file(PCWSTR pszName, char *pBuffer, DWORD Size)
{
    DWORD Read = 0;
    HANDLE hFile = CreateFileW(pszName, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    BOOL bOk = ReadFile(hFile, pBuffer, Size - 1, &Read, NULL);
    CloseHandle(hFile);
    pBuffer[Read] = 0;
    return bOk;
}

static const char g_E2eConsole[] =
    "<?xml version=\"1.0\"?>\r\n"
    "<MMC_ConsoleFile ConsoleVersion=\"2.0\" ProgramMode=\"Author\">\r\n"
    "<ConsoleFileID>{00000000-0000-0000-0000-000000000000}</ConsoleFileID>\r\n"
    "<FrameState ShowStatusBar=\"true\"><WindowPlacement ShowCommand=\"SW_SHOWNORMAL\">"
    "<Point Name=\"MinPosition\" X=\"-1\" Y=\"-1\"/><Point Name=\"MaxPosition\" X=\"-1\" Y=\"-1\"/>"
    "<Rectangle Name=\"NormalPosition\" Top=\"0\" Bottom=\"400\" Left=\"0\" Right=\"600\"/></WindowPlacement></FrameState>\r\n"
    "<Views><View ID=\"1\" ScopePaneWidth=\"150\" ActionsPaneWidth=\"-1\">"
    "<BookMark Name=\"RootNode\" NodeID=\"1\"/><BookMark Name=\"SelectedNode\" NodeID=\"1\"/>"
    "<ViewOptions ViewMode=\"Report\" ScopePaneVisible=\"true\" ActionsPaneVisible=\"false\" DescriptionBarVisible=\"false\""
    " DefaultColumn0Width=\"200\" DefaultColumn1Width=\"0\"/></View></Views>\r\n"
    "<ScopeTree><SnapinCache/><Nodes>"
    "<Node ID=\"1\" ImageIdx=\"0\" CLSID=\"{0EECDFDE-1153-423E-9071-0DFD2D883880}\" Preload=\"true\"><Nodes/>"
    "<String Name=\"Host test\"/><Bitmaps/>"
    "<ComponentDatas><ComponentData><GUID Name=\"Snapin\">{0EECDFDE-1153-423E-9071-0DFD2D883880}</GUID>"
    "<Stream>c2VlZA==</Stream></ComponentData></ComponentDatas><Components/></Node>"
    "</Nodes></ScopeTree></MMC_ConsoleFile>\r\n";

static void
test_console_program(PCWSTR pMode)
{
    WCHAR szSystem[MAX_PATH], szProgram[MAX_PATH], szDir[MAX_PATH], szDll[MAX_PATH], szConsole[MAX_PATH], szLog[MAX_PATH];
    WCHAR szCommand[3 * MAX_PATH];
    WCHAR szKey[200];
    PROCESS_INFORMATION pi;
    STARTUPINFOW si;
    char Log[2048];
    DWORD Exit = 0;
    IXMLDOMDocument *pDocument = NULL;
    HRESULT hr;
    BOOL bOk;
    const char *pPos;
    static const char *Expected[] = { "Initialize\n", "Load seed\n", "Component\n", "Show\n", "Row 0\n", "Window 1\n",
                                      "Expand\n", "Insert1 0\n", "Insert2 0\n",
                                      "Save seed+expanded\n", "ComponentDestroy\n", "Destroy\n", "Release\n" };

    GetSystemDirectoryW(szSystem, _countof(szSystem));
    wcscpy(szProgram, szSystem);
    wcscat(szProgram, L"\\mmc_new.exe");

    GetModuleFileNameW(NULL, szDll, _countof(szDll));
    wcsrchr(szDll, L'\\')[1] = 0;
    wcscat(szDll, L"mmchostsnap.dll");

    if (GetFileAttributesW(szProgram) == INVALID_FILE_ATTRIBUTES || GetFileAttributesW(szDll) == INVALID_FILE_ATTRIBUTES)
    {
        skip("the console program or the test snap-in is not installed\n");
        return;
    }

    GetTempPathW(_countof(szDir), szDir);
    wcscpy(szConsole, szDir);
    wcscat(szConsole, L"mmchoste2e.msc");
    wcscpy(szLog, szDir);
    wcscat(szLog, L"mmchoste2e.log");
    DeleteFileW(szLog);

    /* register: the class, and the snap-in */
    wcscpy(szKey, L"SOFTWARE\\Classes\\CLSID\\");
    wcscat(szKey, g_E2eClsid);
    wcscat(szKey, L"\\InprocServer32");
    bOk = set_reg_string(HKEY_LOCAL_MACHINE, szKey, NULL, szDll) &&
               set_reg_string(HKEY_LOCAL_MACHINE, szKey, L"ThreadingModel", L"Apartment");
    wcscpy(szKey, g_SnapInsKey);
    wcscat(szKey, g_E2eClsid);
    bOk = bOk && set_reg_string(HKEY_LOCAL_MACHINE, szKey, L"NameString", L"Host test snap-in") &&
          set_reg_string(HKEY_LOCAL_MACHINE, szKey, L"About", g_E2eAbout);
    wcscat(szKey, L"\\StandAlone");
    bOk = bOk && set_reg_string(HKEY_LOCAL_MACHINE, szKey, NULL, L"");
    if (!bOk)
    {
        skip("cannot register the test snap-in\n");
        goto cleanup;
    }

    ok(write_file(szConsole, g_E2eConsole), "write the console file\n");
    SetEnvironmentVariableW(L"MMCHOSTSNAP_LOG", szLog);
    SetEnvironmentVariableW(L"MMCHOSTSNAP_MODE", pMode);

    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    wsprintfW(szCommand, L"\"%ls\" \"%ls\"", szProgram, szConsole);
    if (!CreateProcessW(szProgram, szCommand, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
    {
        ok(0, "cannot start the console program: %lu\n", GetLastError());
        goto cleanup;
    }

    if (WaitForSingleObject(pi.hProcess, 40000) != WAIT_OBJECT_0)
    {
        ok(0, "the console program did not close itself\n");
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
    }
    GetExitCodeProcess(pi.hProcess, &Exit);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    ok(Exit == 0, "exit code %lu\n", Exit);

    Log[0] = 0;
    ok(read_file(szLog, Log, sizeof(Log)), "read the log\n");

    /* what the snap-in saw, in order */
    pPos = Log;
    for (int i = 0; i < (pMode ? 0 : (int)_countof(Expected)); i++)
    {
        const char *pFound = strstr(pPos, Expected[i]);
        ok(pFound != NULL, "log line %d: %s", i, Expected[i]);
        if (pFound == NULL)
            break;
        pPos = pFound + strlen(Expected[i]);
    }
    trace("log:\n%s", Log);

    if (pMode != NULL)
    {
        /* the close or File New was asked for from inside a call of the snap-in: it waited, then happened once */
        int Destroys = 0;
        for (pPos = Log; (pPos = strstr(pPos, "\nDestroy\n")) != NULL; pPos += 8)
            Destroys++;
        ok(strstr(Log, "Pumped alive 1") != NULL, "the window stayed while the call ran\n");
        ok(Destroys == 1, "the snap-in was destroyed %d times\n", Destroys);
        if (wcscmp(pMode, L"add") == 0)
        {
            /* the dialog ran, and it was closed after the call had returned */
            const char *pPumped = strstr(Log, "Pumped alive");
            const char *pClosed = strstr(Log, "Dialog closed");
            ok(pClosed != NULL, "the Add/Remove Snap-in dialog was used\n");
            ok(pPumped != NULL && pClosed != NULL && pPumped < pClosed,
               "the Add/Remove Snap-in dialog ran while a call into a snap-in was running\n");
        }
        if (wcscmp(pMode, L"prompt") == 0)
        {
            /* The frame was a button on the task bar and was asked to close three times from outside while the prompt was up.
               Measured on Windows 10 (Disk Management's Format dialog): the frame is disabled while the prompt is up, the
               close requests change nothing visible, the minimized frame is not restored, and the console closes once the
               prompt is answered. */
            ok(strstr(Log, "Prompt frame enabled 0 iconic 1 prompt enabled 1") != NULL,
               "while the prompt was up the frame was disabled and stayed minimized, the prompt could be answered\n");
            const char *pAnswered = strstr(Log, "Prompt answered");
            const char *pPumped = strstr(Log, "Pumped alive");
            ok(pAnswered != NULL && strstr(Log, "Prompt returned") != NULL && pPumped != NULL, "the prompt was answered and the call returned\n");
        }
        goto cleanup;
    }

    /* the file was saved, with the new data of the snap-in */
    hr = LoadHardenedDom(szConsole, &pDocument);
    ok(hr == S_OK, "the saved console loads: 0x%lx\n", hr);
    if (pDocument)
    {
        IXMLDOMNode *pNode = NULL;
        BSTR bstrQuery = SysAllocString(L"//ComponentData/Stream");
        hr = pDocument->selectSingleNode(bstrQuery, &pNode);
        SysFreeString(bstrQuery);
        ok(hr == S_OK && pNode != NULL, "the saved console has the data of the snap-in: 0x%lx\n", hr);
        if (pNode)
        {
            BSTR bstrText = NULL;
            CAtlStringW Expected64;
            Base64Encode((const BYTE *)"seed+expanded", 13, Expected64);
            pNode->get_text(&bstrText);
            ok(bstrText && wcscmp(bstrText, Expected64.GetString()) == 0, "the data: %ls\n", bstrText ? bstrText : L"(none)");
            SysFreeString(bstrText);
            pNode->Release();
        }
        pDocument->Release();
    }

cleanup:
    SetEnvironmentVariableW(L"MMCHOSTSNAP_LOG", NULL);
    SetEnvironmentVariableW(L"MMCHOSTSNAP_MODE", NULL);
    wcscpy(szKey, L"SOFTWARE\\Classes\\CLSID\\");
    wcscat(szKey, g_E2eClsid);
    delete_tree(HKEY_LOCAL_MACHINE, szKey);
    wcscpy(szKey, g_SnapInsKey);
    wcscat(szKey, g_E2eClsid);
    delete_tree(HKEY_LOCAL_MACHINE, szKey);
    DeleteFileW(szConsole);
    DeleteFileW(szLog);
}

static BOOL g_QueryHookBusy;
static int g_QueryHookCalls;

static void
query_hook(REFIID riid)
{
    if (IsEqualIID(riid, IID_IExtendContextMenu))
    {
        g_QueryHookCalls++;
        g_QueryHookBusy = CHostBusy::IsBusy();
    }
}

/* asking the snap-in for its menu interface is a call into it */
static void
test_extend_menu_is_a_call(void)
{
    ResetHostTest();

    CTestHost Host;
    CScopeTree Tree(&Host);
    CSnapinInstance *pInstance = NULL;
    CScopeNode *pRoot = NULL;

    ok(CSnapinInstance::Create(CLSID_HostTestSnapin, &Tree, &pInstance) == S_OK, "create\n");
    ok(Tree.CreateStaticNode(pInstance, NULL, L"Root", 0, 0, &pRoot) == S_OK, "static node\n");
    pInstance->SetStaticNode(pRoot->Handle);
    ok(pInstance->Initialize() == S_OK, "initialize\n");

    g_QueryHookCalls = 0;
    g_QueryHookBusy = FALSE;
    g_Test.QueryHook = query_hook;
    IExtendContextMenu *pExtend = NULL;
    HRESULT hr = pInstance->QueryExtendContextMenu(&pExtend);
    g_Test.QueryHook = NULL;
    ok(hr == E_NOINTERFACE && pExtend == NULL, "the test snap-in has no menu: 0x%lx\n", hr);
    ok(g_QueryHookCalls == 1, "the snap-in was asked once: %d\n", g_QueryHookCalls);
    ok(g_QueryHookBusy, "the question counted as a call into the snap-in\n");
    ok(!CHostBusy::IsBusy(), "and the count is back at zero\n");

    pInstance->Shutdown();
    delete pInstance;
}

static int g_IdleRuns;
static int g_IdleOrder[300];

static void
idle_thunk(void *pArg)
{
    if (g_IdleRuns < 300)
        g_IdleOrder[g_IdleRuns] = (int)(INT_PTR)pArg;
    g_IdleRuns++;
}

/* what waits for the end of a call is run once, in order, and only when the count is back at zero.
   This row does not fail without the change it goes with: that change is only in the branch for "no memory to queue
   it", which the row cannot reach. It guards the queue as it is. */
static void
test_idle_queue(void)
{
    g_IdleRuns = 0;
    CHostBusy::WhenIdle(idle_thunk, (void *)(INT_PTR)-1);
    ok(g_IdleRuns == 1 && g_IdleOrder[0] == -1, "with no call on the stack it runs at once\n");

    g_IdleRuns = 0;
    {
        CBusyScope Outer;
        for (int i = 0; i < 200; i++)
            CHostBusy::WhenIdle(idle_thunk, (void *)(INT_PTR)i);
        {
            CBusyScope Inner;
        }
        ok(g_IdleRuns == 0, "nothing runs while a call is still on the stack: %d\n", g_IdleRuns);
    }
    ok(g_IdleRuns == 200, "all of them ran: %d\n", g_IdleRuns);
    BOOL bOrder = TRUE;
    for (int i = 0; i < 200 && i < g_IdleRuns; i++)
        if (g_IdleOrder[i] != i)
            bOrder = FALSE;
    ok(bOrder, "in the order they came\n");
    ok(!CHostBusy::IsBusy(), "the count is back at zero\n");
}

static int g_CloseMessages;

static LRESULT CALLBACK
count_close_proc(HWND hWnd, UINT Msg, WPARAM wParam, LPARAM lParam)
{
    if (Msg == WM_USER + 7)
        g_CloseMessages++;
    return DefWindowProcW(hWnd, Msg, wParam, lParam);
}

/* a second ask to close, while the first one waits, is not kept */
static void
test_post_once(void)
{
    WNDCLASSW wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = count_close_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MmcHostPostOnce";
    RegisterClassW(&wc);
    HWND hWnd = CreateWindowW(wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 10, 10, NULL, NULL, wc.hInstance, NULL);
    ok(hWnd != NULL, "the window\n");
    if (!hWnd)
        return;

    g_CloseMessages = 0;
    {
        CBusyScope Busy;
        CHostBusy::PostWhenIdleOnce(hWnd, WM_USER + 7, 0, 0);
        CHostBusy::PostWhenIdleOnce(hWnd, WM_USER + 7, 0, 0);
        CHostBusy::PostWhenIdleOnce(hWnd, WM_USER + 7, 1, 0);       /* another message is kept */
        CHostBusy::PostWhenIdleOnce(hWnd, WM_USER + 7, 0, 0);
    }
    MSG Msg;
    while (PeekMessageW(&Msg, hWnd, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
    ok(g_CloseMessages == 2, "one for each different message: %d\n", g_CloseMessages);

    /* with no call on the stack it is sent as it comes, every time */
    g_CloseMessages = 0;
    CHostBusy::PostWhenIdleOnce(hWnd, WM_USER + 7, 0, 0);
    CHostBusy::PostWhenIdleOnce(hWnd, WM_USER + 7, 0, 0);
    while (PeekMessageW(&Msg, hWnd, 0, 0, PM_REMOVE))
        DispatchMessageW(&Msg);
    ok(g_CloseMessages == 2, "not busy: %d\n", g_CloseMessages);

    DestroyWindow(hWnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
}

START_TEST(MmcHost)
{
    DWORD Cookies[3] = { 0, 0, 0 };
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(hr == S_OK, "CoInitializeEx: 0x%lx\n", hr);

    test_handle_table();
    test_handle_table_reuse_order();
    test_handle_table_limits();
    test_base64();
    test_idle_queue();
    test_post_once();
    test_console_file_reading();

    if (!register_snapin_key(CLSID_HostTestSnapin, TRUE) || !register_snapin_key(CLSID_HostTestNoStandAlone, FALSE))
    {
        skip("cannot write the snap-in registration (needs an administrator)\n");
        unregister_snapin_key(CLSID_HostTestSnapin);
        unregister_snapin_key(CLSID_HostTestNoStandAlone);
        CoUninitialize();
        return;
    }

    if (RegisterHostTestClasses(Cookies))
    {
        test_clsid_rule();
        test_scope_items();
        test_scope_validation();
        test_ownership();
        test_console_interface();
        test_images();
        test_expand_rules();
        test_persistence();
        test_shutdown_order();
        test_failed_initialize();
        test_extend_menu_is_a_call();
        test_console_program(NULL);
        test_console_program(L"close");
        test_console_program(L"new");
        test_console_program(L"add");
        test_console_program(L"prompt");
    }
    else
        skip("cannot register the test classes\n");

    RevokeHostTestClasses(Cookies);
    unregister_snapin_key(CLSID_HostTestSnapin);
    unregister_snapin_key(CLSID_HostTestNoStandAlone);
    CoUninitialize();
}
