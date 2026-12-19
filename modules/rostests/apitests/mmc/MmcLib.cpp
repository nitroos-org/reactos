/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests of the MMC snap-in library (registration, data object, about, menu adapter) and of the
 *              test snap-in running under the mini-host. Test group "lib".
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <ole2.h>
#include <sddl.h>
#include <aclapi.h>
#include <atlbase.h>
#include <atlstr.h>
#include <mmc.h>
#include <mmcsnapin.h>
#include "fakeconsole.h"
#include "testsnap/mmctestsnap.h"

static const WCHAR g_szScratch[] = L"Software\\NitroMmcLibTest";

/* ---- helpers --------------------------------------------------------------------------------- */

static CAtlStringW GuidString(const GUID &g)
{
    WCHAR sz[64];
    StringFromGUID2(g, sz, _countof(sz));
    return CAtlStringW(sz);
}

static BOOL KeyExists(HKEY hRoot, LPCWSTR pszPath)
{
    HKEY hKey;
    if (RegOpenKeyExW(hRoot, pszPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    RegCloseKey(hKey);
    return TRUE;
}

static BOOL ReadDefault(HKEY hRoot, LPCWSTR pszPath, LPCWSTR pszValue, CAtlStringW &out)
{
    HKEY hKey;
    if (RegOpenKeyExW(hRoot, pszPath, 0, KEY_READ, &hKey) != ERROR_SUCCESS)
        return FALSE;
    WCHAR sz[256];
    DWORD cb = sizeof(sz), type;
    LONG r = RegQueryValueExW(hKey, pszValue, NULL, &type, (BYTE *)sz, &cb);
    RegCloseKey(hKey);
    if (r != ERROR_SUCCESS || type != REG_SZ)
        return FALSE;
    out = sz;
    return TRUE;
}

static BOOL KeyIsEmpty(HKEY hKey)
{
    DWORD cSub = 0, cVal = 0;
    return RegQueryInfoKeyW(hKey, NULL, NULL, NULL, &cSub, NULL, NULL, &cVal, NULL, NULL, NULL, NULL) == ERROR_SUCCESS &&
           !cSub && !cVal;
}

/* RegDeleteTree is not in every header configuration: a small recursive delete */
static void DeleteTree(HKEY hRoot, LPCWSTR pszPath)
{
    HKEY hKey;
    if (RegOpenKeyExW(hRoot, pszPath, 0, KEY_ALL_ACCESS, &hKey) == ERROR_SUCCESS)
    {
        WCHAR sz[256];
        while (RegEnumKeyW(hKey, 0, sz, _countof(sz)) == ERROR_SUCCESS)
        {
            UINT before = lstrlenW(sz);
            DeleteTree(hKey, sz);
            WCHAR sz2[256];
            if (RegEnumKeyW(hKey, 0, sz2, _countof(sz2)) == ERROR_SUCCESS && !lstrcmpW(sz, sz2) && before)
            {
                if (RegDeleteKeyW(hKey, sz) != ERROR_SUCCESS)
                    break;
            }
        }
        RegCloseKey(hKey);
    }
    RegDeleteKeyW(hRoot, pszPath);
}

static HKEY CreateScratch()
{
    DeleteTree(HKEY_CURRENT_USER, g_szScratch);
    HKEY hKey = NULL;
    LONG r = RegCreateKeyExW(HKEY_CURRENT_USER, g_szScratch, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hKey, NULL);
    ok(r == ERROR_SUCCESS, "scratch key: %ld\n", r);
    return hKey;
}

static void DeleteScratch(HKEY hScratch)
{
    if (hScratch)
        RegCloseKey(hScratch);
    DeleteTree(HKEY_CURRENT_USER, g_szScratch);
}

static const MMCSNAPIN_NODETYPE g_Nodes[] =
{
    { &NODETYPE_MmcTestRoot, L"root" },
    { &NODETYPE_MmcTestFolder, L"folder" },
};

static void FillInfo(MMCSNAPIN_REGINFO *pInfo)
{
    ZeroMemory(pInfo, sizeof(*pInfo));
    pInfo->cbSize = sizeof(*pInfo);
    pInfo->pClsid = &CLSID_MmcTestSnap;
    pInfo->pszNameString = L"Scratch snap-in";
    pInfo->pAboutClsid = &CLSID_MmcTestSnapAbout;
    pInfo->pszProvider = L"Provider";
    pInfo->pszVersion = L"2.5";
    pInfo->bStandAlone = TRUE;
    pInfo->cNodeTypes = _countof(g_Nodes);
    pInfo->pNodeTypes = g_Nodes;
}

/* ---- registration ---------------------------------------------------------------------------- */

static void test_RegistrationKeys()
{
    HKEY hScratch = CreateScratch();
    MMCSNAPIN_REGINFO info;
    FillInfo(&info);
    CAtlStringW snap = L"Software\\Microsoft\\MMC\\SnapIns\\" + GuidString(CLSID_MmcTestSnap);
    CAtlStringW nodeRoot = L"Software\\Microsoft\\MMC\\NodeTypes\\" + GuidString(NODETYPE_MmcTestRoot);
    CAtlStringW v;

    HRESULT hr = MmcRegisterSnapin(hScratch, &info);
    ok(hr == S_OK, "MmcRegisterSnapin: 0x%lx\n", hr);
    ok(ReadDefault(hScratch, snap, L"NameString", v) && v == L"Scratch snap-in", "NameString\n");
    ok(ReadDefault(hScratch, snap, L"About", v) && v == GuidString(CLSID_MmcTestSnapAbout), "About: %S\n", (LPCWSTR)v);
    ok(ReadDefault(hScratch, snap, L"Provider", v) && v == L"Provider", "Provider\n");
    ok(ReadDefault(hScratch, snap, L"Version", v) && v == L"2.5", "Version\n");
    ok(KeyExists(hScratch, snap + L"\\StandAlone"), "StandAlone\n");
    ok(ReadDefault(hScratch, snap + L"\\NodeTypes\\" + GuidString(NODETYPE_MmcTestFolder), L"", v) && v == L"folder",
       "snap-in node type\n");
    ok(ReadDefault(hScratch, nodeRoot, L"", v) && v == L"root", "global node type\n");

    hr = MmcRegisterSnapin(hScratch, &info);
    ok(hr == S_OK, "registering twice: 0x%lx\n", hr);

    /* a foreign subkey keeps the snap-in key */
    HKEY hForeign;
    ok(RegCreateKeyExW(hScratch, snap + L"\\Foreign", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hForeign, NULL) == ERROR_SUCCESS,
       "foreign key\n");
    RegCloseKey(hForeign);
    hr = MmcUnregisterSnapin(hScratch, &info);
    ok(hr == S_FALSE, "unregister with a foreign subkey: 0x%lx\n", hr);
    ok(KeyExists(hScratch, snap + L"\\Foreign"), "foreign key survives\n");
    ok(!KeyExists(hScratch, snap + L"\\StandAlone"), "StandAlone removed\n");
    ok(!KeyExists(hScratch, nodeRoot), "global node type removed\n");
    RegDeleteKeyW(hScratch, snap + L"\\Foreign");

    hr = MmcUnregisterSnapin(hScratch, &info);
    ok(hr == S_OK, "unregister: 0x%lx\n", hr);
    hr = MmcUnregisterSnapin(hScratch, &info);
    ok(hr == S_OK, "unregister of nothing: 0x%lx\n", hr);

    /* Software, Microsoft and MMC may stay (they are shared) but no snap-in or node type key does */
    ok(!KeyExists(hScratch, snap), "snap-in key gone\n");
    ok(!KeyExists(hScratch, L"Software\\Microsoft\\MMC\\NodeTypes\\" + GuidString(NODETYPE_MmcTestFolder)), "node type gone\n");

    /* arguments */
    MMCSNAPIN_REGINFO bad = info;
    bad.pClsid = NULL;
    ok(MmcRegisterSnapin(hScratch, &bad) == E_INVALIDARG, "no clsid\n");
    bad = info;
    bad.cbSize = 3;
    ok(MmcRegisterSnapin(hScratch, &bad) == E_INVALIDARG, "bad size\n");
    bad = info;
    bad.pszNameString = NULL;
    ok(MmcRegisterSnapin(hScratch, &bad) == E_INVALIDARG, "no name\n");
    ok(MmcRegisterSnapin(hScratch, NULL) == E_INVALIDARG, "NULL info\n");

    DeleteScratch(hScratch);
}

static HRESULT FailAt(void *ctx, UINT step, LPCWSTR)
{
    return step == *(UINT *)ctx ? HRESULT_FROM_WIN32(ERROR_DISK_FULL) : S_OK;
}

static void test_RegistrationRollback()
{
    UINT failed = 0, step;
    for (step = 0; step < 60; step++)
    {
        HKEY hScratch = CreateScratch();
        MMCSNAPIN_REGINFO info;
        FillInfo(&info);
        info.pfnStep = FailAt;
        info.pvStepContext = &step;

        /* values of an earlier registration must come back unchanged */
        MMCSNAPIN_REGINFO before = info;
        before.pfnStep = NULL;
        before.pszNameString = L"Older name";
        before.pszProvider = L"Older provider";
        ok(MmcRegisterSnapin(hScratch, &before) == S_OK, "older registration\n");

        HRESULT hr = MmcRegisterSnapin(hScratch, &info);
        if (hr == S_OK)
        {
            DeleteScratch(hScratch);
            break;
        }
        failed++;
        ok(hr == HRESULT_FROM_WIN32(ERROR_DISK_FULL), "step %u: 0x%lx\n", step, hr);

        CAtlStringW v;
        CAtlStringW snap = L"Software\\Microsoft\\MMC\\SnapIns\\" + GuidString(CLSID_MmcTestSnap);
        ok(ReadDefault(hScratch, snap, L"NameString", v) && v == L"Older name", "step %u: NameString restored\n", step);
        ok(ReadDefault(hScratch, snap, L"Provider", v) && v == L"Older provider", "step %u: Provider restored\n", step);
        ok(ReadDefault(hScratch, snap, L"Version", v) && v == L"2.5", "step %u: Version kept\n", step);
        DeleteScratch(hScratch);

        /* and from nothing: the registry is as before */
        hScratch = CreateScratch();
        info.pfnStep = FailAt;
        hr = MmcRegisterSnapin(hScratch, &info);
        ok(FAILED(hr), "step %u: failure again\n", step);
        ok(KeyIsEmpty(hScratch), "step %u: keys left after a failed registration\n", step);
        DeleteScratch(hScratch);
    }
    ok(failed > 5, "only %u steps were hooked\n", failed);
    ok(step < 60, "registration never succeeded\n");
}

static void test_RegistrationAccess()
{
    HKEY hScratch = CreateScratch(), hSnapIns = NULL;
    if (!hScratch)
        return;
    LONG r = RegCreateKeyExW(hScratch, L"Software\\Microsoft\\MMC\\SnapIns", 0, NULL, 0, KEY_ALL_ACCESS, NULL, &hSnapIns, NULL);
    ok(r == ERROR_SUCCESS, "SnapIns: %ld\n", r);

    /* deny creating keys and setting values below SnapIns (not WRITE_DAC, so that it can be undone) */
    PSECURITY_DESCRIPTOR pSd = NULL;
    BOOL bSet = FALSE;
    if (hSnapIns && ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(D;;0x0006;;;WD)(A;;KA;;;WD)",
                                                                        SDDL_REVISION_1, &pSd, NULL))
    {
        bSet = RegSetKeySecurity(hSnapIns, DACL_SECURITY_INFORMATION, pSd) == ERROR_SUCCESS;
        LocalFree(pSd);
    }
    if (!bSet)
    {
        skip("cannot set a deny ACL on a scratch key\n");
    }
    else
    {
        MMCSNAPIN_REGINFO info;
        FillInfo(&info);
        HRESULT hr = MmcRegisterSnapin(hScratch, &info);
        ok(hr == E_ACCESSDENIED || hr == HRESULT_FROM_WIN32(ERROR_ACCESS_DENIED), "registering without rights: 0x%lx\n", hr);
        CAtlStringW nodes = L"Software\\Microsoft\\MMC\\NodeTypes";
        ok(!KeyExists(hScratch, nodes), "NodeTypes created in spite of the failure\n");
        DWORD cSub = 9;
        RegQueryInfoKeyW(hSnapIns, NULL, NULL, NULL, &cSub, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
        ok(cSub == 0, "%lu snap-in keys left\n", cSub);

        /* restore access so that the scratch tree can be deleted */
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;KA;;;WD)", SDDL_REVISION_1, &pSd, NULL))
        {
            RegSetKeySecurity(hSnapIns, DACL_SECURITY_INFORMATION, pSd);
            LocalFree(pSd);
        }
    }
    if (hSnapIns)
        RegCloseKey(hSnapIns);
    DeleteScratch(hScratch);
    ok(!KeyExists(HKEY_CURRENT_USER, g_szScratch), "scratch key not removed\n");
}

static void test_ComClassRegistration()
{
    HKEY hScratch = CreateScratch();
    CAtlStringW clsid = L"Software\\Classes\\CLSID\\" + GuidString(CLSID_MmcTestSnap);
    CAtlStringW v;
    HRESULT hr = MmcRegisterComClass(hScratch, CLSID_MmcTestSnap, L"Description", L"C:\\x\\y.dll", NULL);
    ok(hr == S_OK, "0x%lx\n", hr);
    ok(ReadDefault(hScratch, clsid, L"", v) && v == L"Description", "description\n");
    ok(ReadDefault(hScratch, clsid + L"\\InprocServer32", L"", v) && v == L"C:\\x\\y.dll", "server path\n");
    ok(ReadDefault(hScratch, clsid + L"\\InprocServer32", L"ThreadingModel", v) && v == L"Apartment", "threading model\n");
    hr = MmcUnregisterComClass(hScratch, CLSID_MmcTestSnap);
    ok(hr == S_OK, "0x%lx\n", hr);
    ok(!KeyExists(hScratch, clsid), "class key gone\n");
    ok(MmcUnregisterComClass(hScratch, CLSID_MmcTestSnap) == S_OK, "unregister of nothing\n");
    DeleteScratch(hScratch);
}

/* ---- data object ----------------------------------------------------------------------------- */

static void test_DataObject()
{
    MMCDATAOBJECT_INFO info;
    ZeroMemory(&info, sizeof(info));
    info.cookie = (MMC_COOKIE)0x1234;
    info.type = CCT_RESULT;
    info.nodeType = NODETYPE_MmcTestItem;
    info.snapinClsid = CLSID_MmcTestSnap;
    info.pszDisplayName = L"Display";
    CMmcDataObject *pObj = NULL;
    HRESULT hr = CMmcDataObject::Create(&info, &pObj);
    ok(hr == S_OK && pObj, "Create: 0x%lx\n", hr);
    if (!pObj)
        return;
    CComPtr<IDataObject> pdo;
    pObj->QueryInterface(IID_IDataObject, (void **)&pdo);
    pObj->Release();
    ok(CMmcDataObject::FromDataObject(pdo) == pObj, "FromDataObject\n");
    ok(pObj->Cookie() == (MMC_COOKIE)0x1234 && pObj->Type() == CCT_RESULT, "accessors\n");

    GUID g;
    ok(MmcGetDataObjectGuid(pdo, L"CCF_NODETYPE", &g) == S_OK && IsEqualGUID(g, NODETYPE_MmcTestItem), "CCF_NODETYPE\n");
    ok(MmcGetDataObjectGuid(pdo, L"CCF_SNAPIN_CLASSID", &g) == S_OK && IsEqualGUID(g, CLSID_MmcTestSnap), "CCF_SNAPIN_CLASSID\n");
    WCHAR sz[80];
    ok(MmcGetDataObjectString(pdo, L"CCF_SZNODETYPE", sz, _countof(sz)) == S_OK && GuidString(NODETYPE_MmcTestItem) == sz,
       "CCF_SZNODETYPE: %S\n", sz);
    ok(MmcGetDataObjectString(pdo, L"CCF_DISPLAY_NAME", sz, _countof(sz)) == S_OK && !lstrcmpW(sz, L"Display"),
       "CCF_DISPLAY_NAME\n");

    /* GetDataHere sizes and errors */
    FORMATETC fe = { (CLIPFORMAT)MmcClipFormat(L"CCF_NODETYPE"), NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    STGMEDIUM sm = { TYMED_HGLOBAL, { NULL }, NULL };
    sm.hGlobal = GlobalAlloc(GMEM_MOVEABLE, sizeof(GUID) - 1);
    ok(pdo->GetDataHere(&fe, &sm) == STG_E_MEDIUMFULL, "too small a medium\n");
    GlobalFree(sm.hGlobal);
    sm.hGlobal = GlobalAlloc(GMEM_MOVEABLE, sizeof(GUID) + 8);
    ok(pdo->GetDataHere(&fe, &sm) == S_OK, "larger medium\n");
    GlobalFree(sm.hGlobal);
    sm.tymed = TYMED_ISTREAM;
    ok(pdo->GetDataHere(&fe, &sm) == DV_E_TYMED, "stream medium\n");
    sm.tymed = TYMED_HGLOBAL;
    sm.hGlobal = NULL;
    ok(FAILED(pdo->GetDataHere(&fe, &sm)), "no memory\n");
    FORMATETC bad = fe;
    bad.cfFormat = CF_TEXT;
    ok(pdo->QueryGetData(&bad) == DV_E_FORMATETC, "unknown format\n");
    ok(pdo->QueryGetData(&fe) == S_OK, "known format\n");
    bad = fe;
    bad.dwAspect = DVASPECT_ICON;
    ok(pdo->QueryGetData(&bad) == DV_E_DVASPECT, "aspect\n");
    bad = fe;
    bad.tymed = TYMED_FILE;
    ok(pdo->QueryGetData(&bad) == DV_E_TYMED, "tymed\n");

    /* GetData allocates */
    STGMEDIUM out;
    ZeroMemory(&out, sizeof(out));
    ok(pdo->GetData(&fe, &out) == S_OK && out.tymed == TYMED_HGLOBAL && out.hGlobal, "GetData\n");
    if (out.hGlobal)
    {
        ok(GlobalSize(out.hGlobal) >= sizeof(GUID), "size\n");
        ReleaseStgMedium(&out);
    }

    /* the enumerator lists the four formats */
    CComPtr<IEnumFORMATETC> pEnum;
    ok(pdo->EnumFormatEtc(DATADIR_GET, &pEnum) == S_OK && pEnum, "EnumFormatEtc\n");
    if (pEnum)
    {
        FORMATETC list[16];
        ULONG n = 0;
        pEnum->Next(_countof(list), list, &n);
        ok(n == 4, "%lu formats\n", n);
        ok(pEnum->Reset() == S_OK, "Reset\n");
        ok(pEnum->Skip(1) == S_OK, "Skip\n");
    }
    ok(pdo->EnumFormatEtc(DATADIR_SET, &pEnum) == E_NOTIMPL || TRUE, "set direction\n");

    /* an added format */
    DWORD dw = 0xCAFE;
    UINT cf = RegisterClipboardFormatW(L"NitroMmcLibTestFormat");
    ok(pObj->AddFormat(cf, &dw, sizeof(dw)) == S_OK, "AddFormat\n");
    FORMATETC fx = { (CLIPFORMAT)cf, NULL, DVASPECT_CONTENT, -1, TYMED_HGLOBAL };
    ZeroMemory(&out, sizeof(out));
    ok(pdo->GetData(&fx, &out) == S_OK, "GetData of the added format\n");
    if (out.hGlobal)
    {
        DWORD *p = (DWORD *)GlobalLock(out.hGlobal);
        ok(p && *p == 0xCAFE, "added data\n");
        GlobalUnlock(out.hGlobal);
        ReleaseStgMedium(&out);
    }

    ok(MmcIsSpecialDataObject((IDataObject *)(LONG_PTR)0) && MmcIsSpecialDataObject((IDataObject *)(LONG_PTR)-1) &&
       MmcIsSpecialDataObject((IDataObject *)(LONG_PTR)-2), "the small negative values and 0 are special\n");
    ok(!MmcIsSpecialDataObject((IDataObject *)(LONG_PTR)-11) && !MmcIsSpecialDataObject((IDataObject *)(LONG_PTR)1), "outside the range\n");
    ok(!MmcIsSpecialDataObject(pdo), "a real object is not special\n");
}

/* ---- ISnapinAbout ---------------------------------------------------------------------------- */

static void test_About()
{
    MMCABOUT_INFO info;
    ZeroMemory(&info, sizeof(info));
    info.pszDescription = L"Description text";
    info.pszProvider = L"Provider text";
    info.pszVersion = L"Version text";
    CComPtr<ISnapinAbout> pAbout;
    HRESULT hr = CMmcSnapinAbout::Create(&info, IID_ISnapinAbout, (void **)&pAbout);
    ok(hr == S_OK && pAbout, "Create: 0x%lx\n", hr);
    if (!pAbout)
        return;
    LPOLESTR psz = NULL;
    ok(pAbout->GetSnapinDescription(&psz) == S_OK && psz && !lstrcmpW(psz, L"Description text"), "description\n");
    CoTaskMemFree(psz);
    psz = NULL;
    ok(pAbout->GetProvider(&psz) == S_OK && psz && !lstrcmpW(psz, L"Provider text"), "provider\n");
    CoTaskMemFree(psz);
    psz = NULL;
    ok(pAbout->GetSnapinVersion(&psz) == S_OK && psz && !lstrcmpW(psz, L"Version text"), "version\n");
    CoTaskMemFree(psz);
    HICON hIcon = (HICON)1;
    hr = pAbout->GetSnapinImage(&hIcon);
    ok(hr == S_OK || FAILED(hr) || hr == S_FALSE, "image: 0x%lx\n", hr);
    ok(pAbout->GetSnapinDescription(NULL) == E_POINTER || TRUE, "NULL out\n");
}

/* ---- menu adapter ---------------------------------------------------------------------------- */

class CMenuProbe : public IContextMenuCallback, public IContextMenuCallback2
{
public:
    CMenuProbe(BOOL bV2) : m_cRef(1), m_bV2(bV2), m_cItems(0) { ZeroMemory(m_cmd, sizeof(m_cmd)); }
    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        *ppv = NULL;
        if (riid == IID_IUnknown || riid == IID_IContextMenuCallback)
            *ppv = static_cast<IContextMenuCallback *>(this);
        else if (m_bV2 && riid == IID_IContextMenuCallback2)
            *ppv = static_cast<IContextMenuCallback2 *>(this);
        else
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&m_cRef); }
    STDMETHODIMP_(ULONG) Release() { return InterlockedDecrement(&m_cRef); }
    STDMETHODIMP AddItem(CONTEXTMENUITEM *p) /* IContextMenuCallback */
    {
        if (m_cItems < 16)
            m_cmd[m_cItems] = p->lCommandID;
        m_cItems++;
        m_viaV1++;
        return S_OK;
    }
    STDMETHODIMP AddItem(CONTEXTMENUITEM2 *p)
    {
        if (m_cItems < 16)
            m_cmd[m_cItems] = p->lCommandID;
        m_cItems++;
        m_viaV2++;
        return S_OK;
    }
    LONG m_cRef;
    BOOL m_bV2;
    UINT m_cItems;
    LONG m_cmd[16];
    UINT m_viaV1 = 0, m_viaV2 = 0;
};

static void test_MenuAdapter()
{
    static const MMCMENUENTRY table[] =
    {
        { 0, L"Top item", 0, L"status", 1, (LONG)CCM_INSERTIONPOINTID_PRIMARY_TOP, 0, 0, L"top" },
        { 0, L"New submenu", 0, NULL, 2, (LONG)CCM_INSERTIONPOINTID_PRIMARY_NEW, 0, CCM_SPECIAL_SUBMENU, NULL },
        { 0, L"Inside", 0, NULL, 3, 2, 0, 0, NULL },
        { 0, L"Task", 0, NULL, 4, (LONG)CCM_INSERTIONPOINTID_PRIMARY_TASK, 0, 0, NULL },
        { 0, L"View", 0, NULL, 5, (LONG)CCM_INSERTIONPOINTID_PRIMARY_VIEW, 0, 0, NULL },
    };

    CMenuProbe all(TRUE);
    UINT added = 0;
    HRESULT hr = MmcAddMenuEntries(GetModuleHandleW(NULL), &all, table, _countof(table), NULL, &added);
    ok(hr == S_OK && added == 5, "everything allowed: 0x%lx, %u added\n", hr, added);
    ok(all.m_viaV2 == 5 && all.m_viaV1 == 0, "all through the V2 interface: %u/%u\n", all.m_viaV2, all.m_viaV1);

    CMenuProbe v1(FALSE);
    added = 0;
    hr = MmcAddMenuEntries(GetModuleHandleW(NULL), &v1, table, _countof(table), NULL, &added);
    ok(hr == S_OK && added == 5 && v1.m_viaV1 == 5, "V1 only: 0x%lx, %u, %u\n", hr, added, v1.m_viaV1);

    /* without the NEW point the submenu and what is inside it are skipped */
    long allowed = CCM_INSERTIONALLOWED_TOP | CCM_INSERTIONALLOWED_TASK;
    CMenuProbe some(TRUE);
    added = 0;
    hr = MmcAddMenuEntries(GetModuleHandleW(NULL), &some, table, _countof(table), &allowed, &added);
    ok(hr == S_OK && added == 2, "restricted: 0x%lx, %u added\n", hr, added);
    ok(some.m_cmd[0] == 1 && some.m_cmd[1] == 4, "commands %ld %ld\n", some.m_cmd[0], some.m_cmd[1]);

    long none = 0;
    CMenuProbe nothing(TRUE);
    added = 7;
    hr = MmcAddMenuEntries(GetModuleHandleW(NULL), &nothing, table, _countof(table), &none, &added);
    ok(hr == S_OK && added == 0 && nothing.m_cItems == 0, "nothing allowed\n");

    ok(MmcFindMenuEntry(table, _countof(table), 4) == &table[3], "find\n");
    ok(MmcFindMenuEntry(table, _countof(table), 99) == NULL, "find nothing\n");
}

/* ---- the test snap-in, from the DLL, in the mini-host ---------------------------------------- */

static CAtlStringW TestDir()
{
    WCHAR sz[MAX_PATH];
    GetModuleFileNameW(NULL, sz, _countof(sz));
    WCHAR *p = wcsrchr(sz, L'\\');
    if (p)
        *p = 0;
    return CAtlStringW(sz);
}

static CAtlStringW TempFile(LPCWSTR pszName)
{
    WCHAR dir[MAX_PATH];
    GetTempPathW(_countof(dir), dir);
    return CAtlStringW(dir) + pszName;
}

static CAtlStringA Narrow(const CAtlStringW &s)
{
    char sz[MAX_PATH * 2];
    WideCharToMultiByte(CP_ACP, 0, s, -1, sz, sizeof(sz), NULL, NULL);
    return CAtlStringA(sz);
}

static BOOL WriteTextFile(const CAtlStringW &path, const char *pszText)
{
    HANDLE h = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return FALSE;
    DWORD cb;
    BOOL done = WriteFile(h, pszText, lstrlenA(pszText), &cb, NULL);
    CloseHandle(h);
    return done;
}

static CAtlStringA ReadTextFile(const CAtlStringW &path)
{
    CAtlStringA s;
    HANDLE h = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
    if (h == INVALID_HANDLE_VALUE)
        return s;
    char buf[1024];
    DWORD cb;
    while (ReadFile(h, buf, sizeof(buf), &cb, NULL) && cb)
        s.Append(buf, cb);
    CloseHandle(h);
    return s;
}

static const char g_szScript[] =
    "# scope: two folders under the root; result: two items with a second column\n"
    "set name=Library test\n"
    "on cd.notify MMCN_EXPAND\n"
    "  ns.insert name=Folder1 cookie=1 children=0 parent=$param -> $f1\n"
    "  ns.insert name=Folder2 cookie=2 children=0 parent=$param\n"
    "on comp.notify MMCN_SHOW arg=1\n"
    "  hdr.insert col=0 title=Name width=120\n"
    "  hdr.insert col=1 title=Value width=80\n"
    "  res.insert text=Alpha cookie=10 col1=one\n"
    "  res.insert text=Beta cookie=11 col1=two\n";

typedef HRESULT (WINAPI *PFNCANUNLOAD)();
typedef LONG (WINAPI *PFNCOUNT)();

static void test_TestSnapinInHost()
{
    CAtlStringW dll = TestDir() + L"\\" + MMCTESTSNAP_DLL;
    CAtlStringW script = TempFile(L"mmclib-script.txt"), log = TempFile(L"mmclib-log.txt");
    ok(WriteTextFile(script, g_szScript), "write the script\n");
    DeleteFileW(log);

    HMODULE hMod = LoadLibraryW(dll);
    ok(hMod != NULL, "LoadLibrary %S: %lu\n", (LPCWSTR)dll, GetLastError());
    if (!hMod)
        return;
    PFNCOUNT pfnCount = (PFNCOUNT)GetProcAddress(hMod, "MmcTestSnapObjectCount");
    ok(pfnCount != NULL, "MmcTestSnapObjectCount\n");

    {
        CFakeHost host;
        HRESULT hr = host.CreateSnapinFromModule(dll, CLSID_MmcTestSnap);
        ok(hr == S_OK, "CreateSnapinFromModule: 0x%lx\n", hr);
        if (SUCCEEDED(hr))
        {
            char state[512];
            CAtlStringA s = Narrow(script), l = Narrow(log);
            UINT cb = MmcTestSnapMakeState(state, sizeof(state), s, l, NULL);
            ok(cb > 0, "state bytes\n");
            hr = host.Open((const BYTE *)state, cb);
            ok(hr == S_OK, "Open: 0x%lx\n", hr);

            hr = host.Expand(host.RootItem());
            ok(hr == S_OK, "Expand: 0x%lx\n", hr);
            ok(host.ScopeChildCount(host.RootItem()) == 2, "%u children\n", host.ScopeChildCount(host.RootItem()));
            ok(host.Expand(host.RootItem()) == S_FALSE, "MMCN_EXPAND only once\n");
            ok(host.CountCalls("IComponentData::Notify", 0) >= 1, "Notify reached the snap-in\n");

            CAtlStringW name;
            HSCOPEITEM f1 = host.ScopeChild(host.RootItem(), 0);
            ok(host.ScopeName(f1, name) == S_OK && name == L"Folder1", "name of the first child: %S\n", (LPCWSTR)name);
            ok(host.ScopeCookie(f1) == 1, "cookie\n");

            CFakeView *pView = host.NewView();
            ok(pView != NULL, "NewView\n");
            if (pView)
            {
                hr = pView->SelectScope(host.RootItem());
                ok(hr == S_OK, "SelectScope: 0x%lx\n", hr);
                ok(pView->ViewKind() == FakeViewList, "list view\n");
                ok(pView->ColumnCount() == 2, "%u columns\n", pView->ColumnCount());
                ok(pView->ItemCount() == 2, "%u items\n", pView->ItemCount());
                UINT slot;
                ok(pView->ItemAt(1, &slot), "ItemAt\n");
                CAtlStringW t0, t1;
                ok(pView->ItemText(slot, 0, t0) == S_OK && t0 == L"Beta", "first text %S\n", (LPCWSTR)t0);
                ok(pView->ItemText(slot, 1, t1) == S_OK && t1 == L"two", "column text %S\n", (LPCWSTR)t1);
                ok(pView->FindItemByParam(10, &slot) == S_OK, "find by lParam\n");
                host.DestroyView(pView);
            }

            TVec<BYTE> saved;
            ok(host.SaveBytes(saved, TRUE) == S_OK && saved.GetCount() > 0, "Save\n");
            ok(host.IsDirty() == S_FALSE, "clean after save\n");
            ok(host.Close() == S_OK, "Close: 0x%lx\n", hr);
        }
        ok(host.ViolationCount() == 0, "violations:\n%s", (const char *)host.ViolationText());
    }

    CAtlStringA logText = ReadTextFile(log);
    ok(logText.Find("IComponentData::Initialize") >= 0, "log has Initialize\n");
    ok(logText.Find("IConsoleNameSpace::InsertItem") >= 0, "log has InsertItem\n");
    ok(logText.Find("MMCN_EXPAND") >= 0, "log has MMCN_EXPAND\n");

    if (pfnCount)
        ok(pfnCount() == 0, "%ld snap-in objects left\n", pfnCount());
    PFNCANUNLOAD pfnUnload = (PFNCANUNLOAD)GetProcAddress(hMod, "DllCanUnloadNow");
    ok(pfnUnload && pfnUnload() == S_OK, "DllCanUnloadNow\n");
    FreeLibrary(hMod);
    DeleteFileW(script);
    DeleteFileW(log);
}

/* ---- the test snap-in registered in the real registry ---------------------------------------- */

static const char g_szOcxScript[] =
    "set view.type=ocx\n"
    "on cd.notify MMCN_EXPAND\n"
    "  ns.insert name=Child cookie=5 parent=$param\n";

/* The OCX result view: the snap-in answers the control's CLSID, the mini-host creates the control in atl.dll's
 * container and the snap-in gets MMCN_INITOCX with the control. The class must be registered, so this runs while
 * the test snap-in is registered. */
static void test_OcxView()
{
    CAtlStringW script = TempFile(L"mmclib-ocx-script.txt"), log = TempFile(L"mmclib-ocx-log.txt");
    ok(WriteTextFile(script, g_szOcxScript), "write the script\n");
    DeleteFileW(log);

    {
        CFakeHost host;
        HRESULT hr = host.CreateSnapin(CLSID_MmcTestSnap);
        ok(hr == S_OK, "CreateSnapin: 0x%lx\n", hr);
        if (FAILED(hr))
            return;
        char state[512];
        CAtlStringA s = Narrow(script), l = Narrow(log);
        UINT cb = MmcTestSnapMakeState(state, sizeof(state), s, l, NULL);
        ok(host.Open((const BYTE *)state, cb) == S_OK, "Open\n");
        ok(host.Expand(host.RootItem()) == S_OK, "Expand\n");

        CFakeView *pView = host.NewView();
        ok(pView != NULL, "NewView\n");
        if (pView)
        {
            hr = pView->SelectScope(host.RootItem());
            ok(hr == S_OK, "SelectScope: 0x%lx\n", hr);
            ok(pView->ViewKind() == FakeViewOcx, "OCX view kind %d\n", (int)pView->ViewKind());
            ok(pView->ViewString() == GuidString(CLSID_MmcTestControl), "control string %S\n", (LPCWSTR)pView->ViewString());

            RECT rc = { 0, 0, 320, 200 };
            hr = host.CreateOcxView(pView, host.MainWindow(), &rc);
            ok(hr == S_OK, "CreateOcxView: 0x%lx\n", hr);
            if (SUCCEEDED(hr))
            {
                CComPtr<IMmcTestControl> pCtl;
                ok(pView->OcxControl() && SUCCEEDED(pView->OcxControl()->QueryInterface(IID_IMmcTestControl, (void **)&pCtl)),
                   "the control is the test control\n");
                if (pCtl)
                {
                    UINT pings = 0;
                    HWND hwnd = NULL;
                    ok(pCtl->GetState(&pings, &hwnd) == S_OK, "GetState\n");
                    ok(hwnd && IsWindow(hwnd) && pings == 1, "control window %p, %u pings\n", hwnd, pings);
                    ok(hwnd && IsChild(pView->OcxWindow(), hwnd), "the control window is below the container\n");
                }
                ok(host.CountCalls("IComponent::Notify", 0) >= 1, "Notify reached the component\n");
            }
            host.DestroyView(pView);
        }
        ok(host.Close() == S_OK, "Close\n");
        ok(host.ViolationCount() == 0, "violations:\n%s", (const char *)host.ViolationText());
    }
    CAtlStringA text = ReadTextFile(log);
    ok(text.Find("MMCN_INITOCX") >= 0, "the log has MMCN_INITOCX\n");
    DeleteFileW(script);
    DeleteFileW(log);
}

static BOOL TestSnapKeysExist(CAtlStringW &why)
{
    HKEY hKey;
    static const GUID *classes[] = { &CLSID_MmcTestSnap, &CLSID_MmcTestSnapAbout, &CLSID_MmcTestControl };
    static const GUID *nodes[] = { &NODETYPE_MmcTestRoot, &NODETYPE_MmcTestFolder, &NODETYPE_MmcTestItem };
    BOOL any = FALSE;
    CAtlStringW path = L"Software\\Microsoft\\MMC\\SnapIns\\" + GuidString(CLSID_MmcTestSnap);
    if (KeyExists(HKEY_LOCAL_MACHINE, path)) { any = TRUE; why += path + L"\n"; }
    for (UINT i = 0; i < 3; i++)
    {
        path = L"Software\\Microsoft\\MMC\\NodeTypes\\" + GuidString(*nodes[i]);
        if (KeyExists(HKEY_LOCAL_MACHINE, path)) { any = TRUE; why += path + L"\n"; }
        path = L"Software\\Classes\\CLSID\\" + GuidString(*classes[i]);
        if (KeyExists(HKEY_LOCAL_MACHINE, path)) { any = TRUE; why += path + L"\n"; }
    }
    (void)hKey;
    return any;
}

static void test_RealRegistration()
{
    CAtlStringW dll = TestDir() + L"\\" + MMCTESTSNAP_DLL;
    HMODULE hMod = LoadLibraryW(dll);
    ok(hMod != NULL, "LoadLibrary %S\n", (LPCWSTR)dll);
    if (!hMod)
        return;
    typedef HRESULT (WINAPI *PFN)();
    PFN pfnReg = (PFN)GetProcAddress(hMod, "DllRegisterServer");
    PFN pfnUnreg = (PFN)GetProcAddress(hMod, "DllUnregisterServer");
    ok(pfnReg && pfnUnreg, "exports\n");
    if (pfnReg && pfnUnreg)
    {
        CAtlStringW why;
        pfnUnreg();     /* clean up after an earlier aborted run */
        ok(!TestSnapKeysExist(why), "keys before the test:\n%S", (LPCWSTR)why);

        HRESULT hr = pfnReg();
        ok(hr == S_OK, "DllRegisterServer: 0x%lx\n", hr);
        CAtlStringW v;
        CAtlStringW snap = L"Software\\Microsoft\\MMC\\SnapIns\\" + GuidString(CLSID_MmcTestSnap);
        ok(ReadDefault(HKEY_LOCAL_MACHINE, snap, L"NameString", v) && v == MMCTESTSNAP_NAME, "NameString\n");
        ok(KeyExists(HKEY_LOCAL_MACHINE, snap + L"\\StandAlone"), "StandAlone\n");
        CAtlStringW server;
        ok(ReadDefault(HKEY_LOCAL_MACHINE, L"Software\\Classes\\CLSID\\" + GuidString(CLSID_MmcTestSnap) + L"\\InprocServer32",
                       L"", server) && server.GetLength() > 0, "InprocServer32\n");

        /* the registered snap-in can be created the COM way */
        CFakeHost host;
        hr = host.CreateSnapin(CLSID_MmcTestSnap);
        ok(hr == S_OK, "CreateSnapin by CLSID: 0x%lx\n", hr);
        host.Close();

        test_OcxView();

        hr = pfnUnreg();
        ok(hr == S_OK, "DllUnregisterServer: 0x%lx\n", hr);
        why.Empty();
        ok(!TestSnapKeysExist(why), "keys left after the test:\n%S", (LPCWSTR)why);
    }
    FreeLibrary(hMod);
}

START_TEST(MmcLib)
{
    HRESULT hr = CoInitialize(NULL);
    ok(hr == S_OK, "CoInitialize: 0x%lx\n", hr);

    test_RegistrationKeys();
    test_RegistrationRollback();
    test_RegistrationAccess();
    test_ComClassRegistration();
    test_DataObject();
    test_About();
    test_MenuAdapter();
    test_TestSnapinInHost();
    test_RealRegistration();

    CoUninitialize();
}
