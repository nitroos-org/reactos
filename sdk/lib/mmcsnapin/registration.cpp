/*
 * PROJECT:     ReactOS MMC snap-in support library
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Writing and removing the documented MMC registry keys and COM class keys
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "mmcsnapin.h"

#define MMC_ROOT_PATH L"Software\\Microsoft\\MMC"

/* ------------------------------------------------------------------------------------------------
 * A registration is a list of writes. Every write that changes something is recorded so that a
 * failure can put the registry back: keys that did not exist are deleted again (deepest first),
 * values that existed get their old data back and values that did not exist are deleted.
 * --------------------------------------------------------------------------------------------- */

#define MAX_REL_PATH 260

class CRegTransaction
{
public:
    CRegTransaction(HKEY hRoot, MMCREGSTEPPROC pfnStep, void *pvContext)
        : m_hRoot(hRoot), m_pfnStep(pfnStep), m_pvContext(pvContext), m_uStep(0),
          m_pUndo(NULL), m_cUndo(0), m_cAlloc(0)
    {
    }

    ~CRegTransaction()
    {
        for (UINT i = 0; i < m_cUndo; i++)
            HeapFree(GetProcessHeap(), 0, m_pUndo[i].pOld);
        HeapFree(GetProcessHeap(), 0, m_pUndo);
    }

    /* Creates every missing component of the relative path. */
    HRESULT EnsureKey(LPCWSTR pszPath)
    {
        WCHAR szPrefix[MAX_REL_PATH];
        SIZE_T len = lstrlenW(pszPath);
        if (len >= MAX_REL_PATH)
            return E_INVALIDARG;

        for (SIZE_T i = 0; i <= len; i++)
        {
            if (pszPath[i] != L'\\' && pszPath[i] != L'\0')
                continue;

            memcpy(szPrefix, pszPath, i * sizeof(WCHAR));
            szPrefix[i] = L'\0';

            HKEY hKey;
            LONG err = RegOpenKeyExW(m_hRoot, szPrefix, 0, KEY_READ, &hKey);
            if (err == ERROR_SUCCESS)
            {
                RegCloseKey(hKey);
                continue;
            }
            if (err != ERROR_FILE_NOT_FOUND)
                return HRESULT_FROM_WIN32(err);

            HRESULT hr = Step(szPrefix);
            if (FAILED(hr))
                return hr;

            DWORD dwDisp;
            err = RegCreateKeyExW(m_hRoot, szPrefix, 0, NULL, 0, KEY_READ | KEY_WRITE, NULL, &hKey, &dwDisp);
            if (err != ERROR_SUCCESS)
                return HRESULT_FROM_WIN32(err);
            RegCloseKey(hKey);

            if (dwDisp == REG_CREATED_NEW_KEY)
            {
                hr = Push(UNDO_KEY, szPrefix, NULL, FALSE, 0, NULL, 0);
                if (FAILED(hr))
                {
                    /* we created it and cannot record it: remove it right away */
                    RegDeleteKeyW(m_hRoot, szPrefix);
                    return hr;
                }
            }
        }
        return S_OK;
    }

    /* Sets a REG_SZ value (pszName NULL = the default value) on an existing key. */
    HRESULT SetString(LPCWSTR pszPath, LPCWSTR pszName, LPCWSTR pszValue)
    {
        HKEY hKey;
        LONG err = RegOpenKeyExW(m_hRoot, pszPath, 0, KEY_READ | KEY_WRITE, &hKey);
        if (err != ERROR_SUCCESS)
            return HRESULT_FROM_WIN32(err);

        HRESULT hr = S_OK;
        DWORD dwType = 0, cbOld = 0;
        BYTE *pOld = NULL;
        BOOL bExisted = FALSE;

        err = RegQueryValueExW(hKey, pszName, NULL, &dwType, NULL, &cbOld);
        if (err == ERROR_SUCCESS)
        {
            bExisted = TRUE;
            pOld = (BYTE *)HeapAlloc(GetProcessHeap(), 0, cbOld ? cbOld : 1);
            if (!pOld)
            {
                hr = E_OUTOFMEMORY;
            }
            else
            {
                DWORD cb = cbOld;
                err = RegQueryValueExW(hKey, pszName, NULL, &dwType, pOld, &cb);
                if (err != ERROR_SUCCESS)
                    hr = HRESULT_FROM_WIN32(err);
                cbOld = cb;
            }
        }
        else if (err != ERROR_FILE_NOT_FOUND)
        {
            hr = HRESULT_FROM_WIN32(err);
        }

        if (SUCCEEDED(hr))
            hr = Step(pszName ? pszName : L"(Default)");

        if (SUCCEEDED(hr))
        {
            err = RegSetValueExW(hKey, pszName, 0, REG_SZ, (const BYTE *)pszValue,
                                 (lstrlenW(pszValue) + 1) * sizeof(WCHAR));
            if (err != ERROR_SUCCESS)
                hr = HRESULT_FROM_WIN32(err);
        }

        if (SUCCEEDED(hr))
        {
            /* the record owns pOld from here on */
            hr = Push(UNDO_VALUE, pszPath, pszName, bExisted, dwType, pOld, cbOld);
            if (SUCCEEDED(hr))
                pOld = NULL;
            else if (bExisted)
                RegSetValueExW(hKey, pszName, 0, dwType, pOld, cbOld);
            else
                RegDeleteValueW(hKey, pszName);
        }

        HeapFree(GetProcessHeap(), 0, pOld);
        RegCloseKey(hKey);
        return hr;
    }

    /* Undo everything recorded, newest first. */
    void Rollback()
    {
        while (m_cUndo)
        {
            UNDO &u = m_pUndo[--m_cUndo];
            if (u.kind == UNDO_KEY)
            {
                RegDeleteKeyW(m_hRoot, u.szPath);
            }
            else
            {
                HKEY hKey;
                if (RegOpenKeyExW(m_hRoot, u.szPath, 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS)
                {
                    LPCWSTR pszName = u.szName[0] ? u.szName : NULL;
                    if (u.bExisted)
                        RegSetValueExW(hKey, pszName, 0, u.dwType, u.pOld, u.cbOld);
                    else
                        RegDeleteValueW(hKey, pszName);
                    RegCloseKey(hKey);
                }
            }
            HeapFree(GetProcessHeap(), 0, u.pOld);
            u.pOld = NULL;
        }
    }

    /* The registration is complete: forget the undo records. */
    void Commit()
    {
        for (UINT i = 0; i < m_cUndo; i++)
        {
            HeapFree(GetProcessHeap(), 0, m_pUndo[i].pOld);
            m_pUndo[i].pOld = NULL;
        }
        m_cUndo = 0;
    }

private:
    enum UNDO_KIND { UNDO_KEY, UNDO_VALUE };

    struct UNDO
    {
        UNDO_KIND kind;
        WCHAR     szPath[MAX_REL_PATH];
        WCHAR     szName[48];
        BOOL      bExisted;
        DWORD     dwType;
        BYTE     *pOld;
        DWORD     cbOld;
    };

    HRESULT Step(LPCWSTR pszWhat)
    {
        if (!m_pfnStep)
            return S_OK;
        return m_pfnStep(m_pvContext, m_uStep++, pszWhat);
    }

    HRESULT Push(UNDO_KIND kind, LPCWSTR pszPath, LPCWSTR pszName, BOOL bExisted, DWORD dwType, BYTE *pOld, DWORD cbOld)
    {
        if (m_cUndo == m_cAlloc)
        {
            UINT cNew = m_cAlloc ? m_cAlloc * 2 : 16;
            UNDO *p = (UNDO *)(m_pUndo ? HeapReAlloc(GetProcessHeap(), 0, m_pUndo, cNew * sizeof(UNDO))
                                       : HeapAlloc(GetProcessHeap(), 0, cNew * sizeof(UNDO)));
            if (!p)
                return E_OUTOFMEMORY;
            m_pUndo = p;
            m_cAlloc = cNew;
        }
        UNDO &u = m_pUndo[m_cUndo];
        u.kind = kind;
        lstrcpynW(u.szPath, pszPath, MAX_REL_PATH);
        lstrcpynW(u.szName, pszName ? pszName : L"", _countof(u.szName));
        u.bExisted = bExisted;
        u.dwType = dwType;
        u.pOld = pOld;
        u.cbOld = cbOld;
        m_cUndo++;
        return S_OK;
    }

    HKEY            m_hRoot;
    MMCREGSTEPPROC  m_pfnStep;
    void           *m_pvContext;
    UINT            m_uStep;
    UNDO           *m_pUndo;
    UINT            m_cUndo;
    UINT            m_cAlloc;
};

static HRESULT BuildPath(WCHAR *pszOut, UINT cchOut, LPCWSTR pszA, LPCWSTR pszB, LPCWSTR pszC = NULL,
                         LPCWSTR pszD = NULL, LPCWSTR pszE = NULL)
{
    LPCWSTR parts[] = { pszA, pszB, pszC, pszD, pszE };
    UINT used = 0;
    pszOut[0] = L'\0';
    for (UINT i = 0; i < _countof(parts); i++)
    {
        if (!parts[i])
            continue;
        UINT len = lstrlenW(parts[i]);
        UINT need = len + (used ? 1 : 0);
        if (used + need + 1 > cchOut)
            return E_INVALIDARG;
        if (used)
            pszOut[used++] = L'\\';
        memcpy(pszOut + used, parts[i], len * sizeof(WCHAR));
        used += len;
        pszOut[used] = L'\0';
    }
    return S_OK;
}

static void GuidToString(const GUID &guid, WCHAR *psz /* 39 */)
{
    StringFromGUID2(guid, psz, 39);
}

static HRESULT CheckInfo(const MMCSNAPIN_REGINFO *pInfo)
{
    if (!pInfo || pInfo->cbSize != sizeof(*pInfo) || !pInfo->pClsid)
        return E_INVALIDARG;
    if (!pInfo->pszNameString && !pInfo->pszNameStringIndirect)
        return E_INVALIDARG;
    if (pInfo->cNodeTypes && !pInfo->pNodeTypes)
        return E_INVALIDARG;
    for (UINT i = 0; i < pInfo->cNodeTypes; i++)
    {
        if (!pInfo->pNodeTypes[i].pGuid || !pInfo->pNodeTypes[i].pszName)
            return E_INVALIDARG;
    }
    return S_OK;
}

HRESULT MmcRegisterSnapin(HKEY hRoot, const MMCSNAPIN_REGINFO *pInfo)
{
    HRESULT hr = CheckInfo(pInfo);
    if (FAILED(hr))
        return hr;
    if (!hRoot)
        return E_INVALIDARG;

    WCHAR szClsid[39], szGuid[39];
    WCHAR szSnapin[MAX_REL_PATH], szPath[MAX_REL_PATH];
    GuidToString(*pInfo->pClsid, szClsid);

    CRegTransaction txn(hRoot, pInfo->pfnStep, pInfo->pvStepContext);

    hr = BuildPath(szSnapin, _countof(szSnapin), MMC_ROOT_PATH, L"SnapIns", szClsid);
    if (SUCCEEDED(hr))
        hr = txn.EnsureKey(szSnapin);

    if (SUCCEEDED(hr) && pInfo->pszNameString)
        hr = txn.SetString(szSnapin, L"NameString", pInfo->pszNameString);
    if (SUCCEEDED(hr) && pInfo->pszNameStringIndirect)
        hr = txn.SetString(szSnapin, L"NameStringIndirect", pInfo->pszNameStringIndirect);
    if (SUCCEEDED(hr) && pInfo->pAboutClsid)
    {
        GuidToString(*pInfo->pAboutClsid, szGuid);
        hr = txn.SetString(szSnapin, L"About", szGuid);
    }
    if (SUCCEEDED(hr) && pInfo->pszProvider)
        hr = txn.SetString(szSnapin, L"Provider", pInfo->pszProvider);
    if (SUCCEEDED(hr) && pInfo->pszVersion)
        hr = txn.SetString(szSnapin, L"Version", pInfo->pszVersion);

    if (SUCCEEDED(hr) && pInfo->bStandAlone)
    {
        hr = BuildPath(szPath, _countof(szPath), szSnapin, L"StandAlone");
        if (SUCCEEDED(hr))
            hr = txn.EnsureKey(szPath);
    }

    for (UINT i = 0; SUCCEEDED(hr) && i < pInfo->cNodeTypes; i++)
    {
        GuidToString(*pInfo->pNodeTypes[i].pGuid, szGuid);

        /* SnapIns\{clsid}\NodeTypes\{guid} */
        hr = BuildPath(szPath, _countof(szPath), szSnapin, L"NodeTypes", szGuid);
        if (SUCCEEDED(hr))
            hr = txn.EnsureKey(szPath);
        if (SUCCEEDED(hr))
            hr = txn.SetString(szPath, NULL, pInfo->pNodeTypes[i].pszName);

        /* NodeTypes\{guid} */
        if (SUCCEEDED(hr))
            hr = BuildPath(szPath, _countof(szPath), MMC_ROOT_PATH, L"NodeTypes", szGuid);
        if (SUCCEEDED(hr))
            hr = txn.EnsureKey(szPath);
        if (SUCCEEDED(hr))
            hr = txn.SetString(szPath, NULL, pInfo->pNodeTypes[i].pszName);
    }

    if (FAILED(hr))
    {
        txn.Rollback();
        return hr;
    }
    txn.Commit();
    return S_OK;
}

/* ------------------------------------------------------------------------------------------------
 * Unregistration
 * --------------------------------------------------------------------------------------------- */

static LONG CountSubKeys(HKEY hRoot, LPCWSTR pszPath, DWORD *pcSubKeys)
{
    HKEY hKey;
    LONG err = RegOpenKeyExW(hRoot, pszPath, 0, KEY_READ, &hKey);
    if (err != ERROR_SUCCESS)
        return err;
    err = RegQueryInfoKeyW(hKey, NULL, NULL, NULL, pcSubKeys, NULL, NULL, NULL, NULL, NULL, NULL, NULL);
    RegCloseKey(hKey);
    return err;
}

/* Deletes a key that must have no subkeys. A missing key counts as deleted. */
static HRESULT DeleteLeafKey(HKEY hRoot, LPCWSTR pszPath)
{
    LONG err = RegDeleteKeyW(hRoot, pszPath);
    if (err == ERROR_SUCCESS || err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
        return S_OK;
    return HRESULT_FROM_WIN32(err);
}

/* True if SnapIns\<any>\NodeTypes\{guid} exists for a snap-in other than pszExcept. */
static BOOL NodeTypeStillUsed(HKEY hRoot, LPCWSTR pszExceptClsid, LPCWSTR pszGuid)
{
    WCHAR szSnapIns[MAX_REL_PATH];
    if (FAILED(BuildPath(szSnapIns, _countof(szSnapIns), MMC_ROOT_PATH, L"SnapIns")))
        return TRUE;

    HKEY hSnapIns;
    if (RegOpenKeyExW(hRoot, szSnapIns, 0, KEY_READ, &hSnapIns) != ERROR_SUCCESS)
        return FALSE;

    BOOL bUsed = FALSE;
    for (DWORD i = 0; !bUsed; i++)
    {
        WCHAR szName[MAX_REL_PATH];
        DWORD cch = _countof(szName);
        LONG err = RegEnumKeyExW(hSnapIns, i, szName, &cch, NULL, NULL, NULL, NULL);
        if (err != ERROR_SUCCESS)
            break;
        if (!lstrcmpiW(szName, pszExceptClsid))
            continue;

        WCHAR szPath[MAX_REL_PATH];
        if (FAILED(BuildPath(szPath, _countof(szPath), szName, L"NodeTypes", pszGuid)))
            continue;
        HKEY hKey;
        if (RegOpenKeyExW(hSnapIns, szPath, 0, KEY_READ, &hKey) == ERROR_SUCCESS)
        {
            RegCloseKey(hKey);
            bUsed = TRUE;
        }
    }
    RegCloseKey(hSnapIns);
    return bUsed;
}

HRESULT MmcUnregisterSnapin(HKEY hRoot, const MMCSNAPIN_REGINFO *pInfo)
{
    HRESULT hr = CheckInfo(pInfo);
    if (FAILED(hr))
        return hr;
    if (!hRoot)
        return E_INVALIDARG;

    WCHAR szClsid[39], szGuid[39];
    WCHAR szSnapin[MAX_REL_PATH], szPath[MAX_REL_PATH];
    GuidToString(*pInfo->pClsid, szClsid);

    hr = BuildPath(szSnapin, _countof(szSnapin), MMC_ROOT_PATH, L"SnapIns", szClsid);
    if (FAILED(hr))
        return hr;

    HRESULT hrResult = S_OK;

    /* the node types first: our subkeys of the snap-in key, then the shared global key */
    for (UINT i = 0; i < pInfo->cNodeTypes; i++)
    {
        GuidToString(*pInfo->pNodeTypes[i].pGuid, szGuid);

        hr = BuildPath(szPath, _countof(szPath), szSnapin, L"NodeTypes", szGuid);
        if (SUCCEEDED(hr))
            hr = DeleteLeafKey(hRoot, szPath);
        if (FAILED(hr))
            return hr;

        if (!NodeTypeStillUsed(hRoot, szClsid, szGuid))
        {
            hr = BuildPath(szPath, _countof(szPath), MMC_ROOT_PATH, L"NodeTypes", szGuid);
            if (FAILED(hr))
                return hr;
            DWORD cSub = 0;
            LONG err = CountSubKeys(hRoot, szPath, &cSub);
            if (err == ERROR_SUCCESS && cSub == 0)
            {
                hr = DeleteLeafKey(hRoot, szPath);
                if (FAILED(hr))
                    return hr;
            }
        }
    }

    hr = BuildPath(szPath, _countof(szPath), szSnapin, L"NodeTypes");
    if (SUCCEEDED(hr))
    {
        DWORD cSub = 0;
        if (CountSubKeys(hRoot, szPath, &cSub) == ERROR_SUCCESS && cSub == 0)
            hr = DeleteLeafKey(hRoot, szPath);
    }
    if (FAILED(hr))
        return hr;

    hr = BuildPath(szPath, _countof(szPath), szSnapin, L"StandAlone");
    if (SUCCEEDED(hr))
    {
        DWORD cSub = 0;
        if (CountSubKeys(hRoot, szPath, &cSub) == ERROR_SUCCESS && cSub == 0)
            hr = DeleteLeafKey(hRoot, szPath);
    }
    if (FAILED(hr))
        return hr;

    /* the snap-in key: only if nothing foreign is below it; otherwise remove our values only */
    DWORD cSub = 0;
    LONG err = CountSubKeys(hRoot, szSnapin, &cSub);
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
        return S_OK;
    if (err != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(err);

    if (cSub == 0)
        return DeleteLeafKey(hRoot, szSnapin);

    HKEY hKey;
    err = RegOpenKeyExW(hRoot, szSnapin, 0, KEY_SET_VALUE, &hKey);
    if (err != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(err);
    static const WCHAR *const s_Values[] = { L"NameString", L"NameStringIndirect", L"About", L"Provider", L"Version" };
    for (UINT i = 0; i < _countof(s_Values); i++)
    {
        err = RegDeleteValueW(hKey, s_Values[i]);
        if (err != ERROR_SUCCESS && err != ERROR_FILE_NOT_FOUND)
            hrResult = HRESULT_FROM_WIN32(err);
    }
    RegCloseKey(hKey);
    return FAILED(hrResult) ? hrResult : S_FALSE;
}

/* ------------------------------------------------------------------------------------------------
 * COM class registration
 * --------------------------------------------------------------------------------------------- */

HRESULT MmcRegisterComClass(HKEY hRoot, REFCLSID rclsid, LPCWSTR pszDescription,
                            LPCWSTR pszDllPath, LPCWSTR pszThreadingModel)
{
    if (!hRoot || !pszDescription || !pszDllPath)
        return E_INVALIDARG;
    if (!pszThreadingModel)
        pszThreadingModel = L"Apartment";

    WCHAR szClsid[39], szClass[MAX_REL_PATH], szServer[MAX_REL_PATH];
    GuidToString(rclsid, szClsid);

    HRESULT hr = BuildPath(szClass, _countof(szClass), L"Software\\Classes\\CLSID", szClsid);
    if (SUCCEEDED(hr))
        hr = BuildPath(szServer, _countof(szServer), szClass, L"InprocServer32");
    if (FAILED(hr))
        return hr;

    CRegTransaction txn(hRoot, NULL, NULL);
    hr = txn.EnsureKey(szServer);
    if (SUCCEEDED(hr))
        hr = txn.SetString(szClass, NULL, pszDescription);
    if (SUCCEEDED(hr))
        hr = txn.SetString(szServer, NULL, pszDllPath);
    if (SUCCEEDED(hr))
        hr = txn.SetString(szServer, L"ThreadingModel", pszThreadingModel);

    if (FAILED(hr))
    {
        txn.Rollback();
        return hr;
    }
    txn.Commit();
    return S_OK;
}

HRESULT MmcUnregisterComClass(HKEY hRoot, REFCLSID rclsid)
{
    if (!hRoot)
        return E_INVALIDARG;

    WCHAR szClsid[39], szClass[MAX_REL_PATH], szServer[MAX_REL_PATH];
    GuidToString(rclsid, szClsid);

    HRESULT hr = BuildPath(szClass, _countof(szClass), L"Software\\Classes\\CLSID", szClsid);
    if (SUCCEEDED(hr))
        hr = BuildPath(szServer, _countof(szServer), szClass, L"InprocServer32");
    if (FAILED(hr))
        return hr;

    hr = DeleteLeafKey(hRoot, szServer);
    if (FAILED(hr))
        return hr;

    DWORD cSub = 0;
    LONG err = CountSubKeys(hRoot, szClass, &cSub);
    if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
        return S_OK;
    if (err != ERROR_SUCCESS)
        return HRESULT_FROM_WIN32(err);
    if (cSub == 0)
        return DeleteLeafKey(hRoot, szClass);
    return S_FALSE;
}
