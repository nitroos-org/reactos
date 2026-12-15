/*
 * PROJECT:     shell32
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     The Internet folder: items that are URLs (any scheme)
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The item layout is private to this folder: [WORD cb][BYTE PT_INTERNET_URL][BYTE 0][WCHAR url[], NUL terminated].
 * What a program sees through the shell API (parse succeeds for any URL, the names, the attributes) was measured on
 * Windows 10; the bytes of an item are not meant to be the same.
 */

#include "precomp.h"

WINE_DEFAULT_DEBUG_CHANNEL(shell);

#define URLITEM_HEADER_SIZE 4

static BOOL IsSchemeChar(WCHAR ch)
{
    return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9') ||
           ch == L'+' || ch == L'.' || ch == L'-';
}

// Schemes that this folder does not take: the file system, the shell and FTP have folders of their own
static BOOL IsOtherFolderScheme(LPCWSTR psz, UINT cchScheme)
{
    static const WCHAR *s_Other[] = { L"file", L"shell", L"ftp", L"ms-shell-rooted", L"ms-shell-idlist" };
    for (UINT i = 0; i < _countof(s_Other); ++i)
    {
        if (lstrlenW(s_Other[i]) == (int)cchScheme && !_wcsnicmp(psz, s_Other[i], cchScheme))
            return TRUE;
    }
    return FALSE;
}

/* What the parser guarantees about the text of an item: a scheme of two or more scheme characters, then a colon, and
 * not a scheme that has a folder of its own. An item that is read from a shortcut or a stream is checked again. */
static BOOL IsUrlText(const WCHAR *psz, UINT cch)
{
    UINT cchScheme = 0;
    while (cchScheme < cch && IsSchemeChar(psz[cchScheme]))
        ++cchScheme;
    return cchScheme >= 2 && cchScheme < cch && psz[cchScheme] == L':' && !IsOtherFolderScheme(psz, cchScheme);
}

/* The URL of a child item: bounded by the cb of the item, which must hold the NUL. */
static BOOL GetUrlOfItem(LPCITEMIDLIST pidl, const WCHAR **ppsz, UINT *pcch)
{
    if (!pidl || pidl->mkid.cb < URLITEM_HEADER_SIZE + sizeof(WCHAR) ||
        pidl->mkid.abID[0] != PT_INTERNET_URL)
        return FALSE;

    UINT cchMax = (pidl->mkid.cb - URLITEM_HEADER_SIZE) / sizeof(WCHAR);
    const WCHAR *psz = (const WCHAR *)((const BYTE *)pidl + URLITEM_HEADER_SIZE);
    UINT cch = 0;
    while (cch < cchMax && psz[cch])
        ++cch;
    if (cch == cchMax || cch > INTERNETURL_MAX_CCH) // no terminator inside the item, or too long
        return FALSE;
    if (!IsUrlText(psz, cch)) // the text of an item is a URL, whatever wrote the item
        return FALSE;

    *ppsz = psz;
    *pcch = cch;
    return TRUE;
}

BOOL SHELL32_GetInternetUrlFromChild(LPCITEMIDLIST pidlChild, LPWSTR pszUrl, UINT cchUrl)
{
    const WCHAR *psz;
    UINT cch;
    if (!GetUrlOfItem(pidlChild, &psz, &cch) || !pszUrl || cch + 1 > cchUrl)
        return FALSE;
    CopyMemory(pszUrl, psz, cch * sizeof(WCHAR));
    pszUrl[cch] = UNICODE_NULL;
    return TRUE;
}

BOOL SHELL32_GetInternetUrlFromPidl(LPCITEMIDLIST pidl, LPWSTR pszUrl, UINT cchUrl)
{
    if (!pidl || pidl->mkid.cb < sizeof(WORD) + 2 + sizeof(GUID) || !_ILIsSpecialFolder(pidl))
        return FALSE;
    const GUID *pGuid = _ILGetGUIDPointer(pidl);
    if (!pGuid || !IsEqualGUID(*pGuid, CLSID_Internet))
        return FALSE;
    LPCITEMIDLIST pidlItem = ILGetNext(pidl);
    if (!pidlItem || !pidlItem->mkid.cb)
        return FALSE;
    LPCITEMIDLIST pidlEnd = ILGetNext(pidlItem);
    if (!pidlEnd || pidlEnd->mkid.cb) // exactly one item below the folder
        return FALSE;
    return SHELL32_GetInternetUrlFromChild(pidlItem, pszUrl, cchUrl);
}

static BOOL IsScheme(LPCWSTR psz, UINT cchScheme, LPCWSTR pszName)
{
    return lstrlenW(pszName) == (int)cchScheme && !_wcsnicmp(psz, pszName, cchScheme);
}

HRESULT SHELL32_ParseInternetUrl(LPCWSTR pszText, PITEMID_CHILD *ppidlChild)
{
    *ppidlChild = NULL;
    if (!pszText)
        return E_INVALIDARG;

    // scheme ":" ; two or more scheme characters, a single letter is a drive
    UINT cchScheme = 0;
    while (IsSchemeChar(pszText[cchScheme]))
        ++cchScheme;
    if (cchScheme < 2 || pszText[cchScheme] != L':')
        return E_INVALIDARG;
    if (IsOtherFolderScheme(pszText, cchScheme))
        return E_INVALIDARG;

    SIZE_T cchText = wcslen(pszText);
    if (cchText > INTERNETURL_MAX_CCH + 64) // fail early, the trimmed text is checked below
        return E_INVALIDARG;

    // Work buffer: tabs and line feeds are dropped, trailing blanks too, and the fragment is cut off
    CHeapPtr<WCHAR, CLocalAllocator> pszWork;
    if (!pszWork.Allocate(cchText + 1))
        return E_OUTOFMEMORY;
    SIZE_T cch = 0;
    for (SIZE_T i = 0; i < cchText; ++i)
    {
        WCHAR ch = pszText[i];
        if (ch == L'\t' || ch == L'\n')
            continue;
        if (ch == L'#')
            break;
        pszWork[cch++] = ch;
    }
    while (cch > 0 && pszWork[cch - 1] == L' ')
        --cch;
    pszWork[cch] = UNICODE_NULL;
    if (cch > INTERNETURL_MAX_CCH)
        return E_INVALIDARG;

    BOOL bWeb = IsScheme(pszText, cchScheme, L"http") || IsScheme(pszText, cchScheme, L"https");
    BOOL bStream = bWeb || IsScheme(pszText, cchScheme, L"mailto") || IsScheme(pszText, cchScheme, L"javascript");
    (void)bStream;

    // Canonical form: the scheme in lower case, a path of "/" when there is none, dot segments resolved; for web
    // URLs escapes of characters that need none are resolved and blanks are escaped
    DWORD cchCanon = (DWORD)cch * 3 + 16;
    CHeapPtr<WCHAR, CLocalAllocator> pszCanon;
    if (!pszCanon.Allocate(cchCanon))
        return E_OUTOFMEMORY;
    HRESULT hr = UrlCanonicalizeW(pszWork, pszCanon, &cchCanon, bWeb ? URL_UNESCAPE : 0);
    if (FAILED(hr))
        return E_INVALIDARG;
    if (bWeb)
    {
        DWORD cchEsc = cchCanon * 3 + 16;
        CHeapPtr<WCHAR, CLocalAllocator> pszEsc;
        if (!pszEsc.Allocate(cchEsc))
            return E_OUTOFMEMORY;
        hr = UrlEscapeW(pszCanon, pszEsc, &cchEsc, URL_ESCAPE_SPACES_ONLY | URL_DONT_ESCAPE_EXTRA_INFO);
        if (FAILED(hr))
            return E_INVALIDARG;
        pszCanon.Free();
        pszCanon.Attach(pszEsc.Detach());
    }

    if (bWeb)
    {
        // The default port of the scheme is dropped ("http://h:80/" is "http://h/")
        LPWSTR pszAuth = wcsstr(pszCanon, L"://");
        if (pszAuth)
        {
            pszAuth += 3;
            SIZE_T cchAuth = wcscspn(pszAuth, L"/?");
            LPCWSTR pszPort = IsScheme(pszText, cchScheme, L"https") ? L":443" : L":80";
            SIZE_T cchPort = wcslen(pszPort);
            if (cchAuth > cchPort && !wcsncmp(pszAuth + cchAuth - cchPort, pszPort, cchPort))
                MoveMemory(pszAuth + cchAuth - cchPort, pszAuth + cchAuth, (wcslen(pszAuth + cchAuth) + 1) * sizeof(WCHAR));
        }
    }

    SIZE_T cchUrl = wcslen(pszCanon);
    if (!cchUrl || cchUrl > INTERNETURL_MAX_CCH)
        return E_INVALIDARG;

    SIZE_T cb = URLITEM_HEADER_SIZE + (cchUrl + 1) * sizeof(WCHAR);
    if (cb > 0xFFFF - sizeof(WORD)) // the item and the terminator must fit
        return E_INVALIDARG;
    BYTE *pb = (BYTE *)SHAlloc(cb + sizeof(WORD));
    if (!pb)
        return E_OUTOFMEMORY;
    ZeroMemory(pb, cb + sizeof(WORD));
    *(WORD *)pb = (WORD)cb;
    pb[2] = PT_INTERNET_URL;
    pb[3] = 0;
    CopyMemory(pb + URLITEM_HEADER_SIZE, (LPCWSTR)pszCanon, (cchUrl + 1) * sizeof(WCHAR));
    *ppidlChild = (PITEMID_CHILD)pb;
    return S_OK;
}

CInternetFolder::CInternetFolder() :
    m_pidlRoot(NULL)
{
}

CInternetFolder::~CInternetFolder()
{
    if (m_pidlRoot)
        SHFree(m_pidlRoot);
}

HRESULT WINAPI CInternetFolder::ParseDisplayName(HWND hwndOwner, LPBC pbc, LPOLESTR lpszDisplayName, DWORD *pchEaten, PIDLIST_RELATIVE *ppidl, DWORD *pdwAttributes)
{
    if (!ppidl)
        return E_INVALIDARG;
    *ppidl = NULL;
    if (pchEaten)
        *pchEaten = 0;

    PITEMID_CHILD pidl;
    HRESULT hr = SHELL32_ParseInternetUrl(lpszDisplayName, &pidl);
    if (FAILED(hr))
        return hr;

    if (pdwAttributes && *pdwAttributes)
    {
        PCUITEMID_CHILD apidl[1] = { pidl };
        GetAttributesOf(1, apidl, pdwAttributes);
    }
    if (pchEaten)
        *pchEaten = (DWORD)wcslen(lpszDisplayName);
    *ppidl = (PIDLIST_RELATIVE)pidl;
    return S_OK;
}

HRESULT WINAPI CInternetFolder::EnumObjects(HWND hwndOwner, DWORD dwFlags, LPENUMIDLIST *ppEnumIDList)
{
    if (!ppEnumIDList)
        return E_INVALIDARG;
    *ppEnumIDList = NULL;
    return S_FALSE; // nothing to list
}

HRESULT WINAPI CInternetFolder::BindToObject(PCUIDLIST_RELATIVE pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut)
{
    if (ppvOut)
        *ppvOut = NULL;
    return E_NOINTERFACE;
}

HRESULT WINAPI CInternetFolder::BindToStorage(PCUIDLIST_RELATIVE pidl, LPBC pbcReserved, REFIID riid, LPVOID *ppvOut)
{
    if (ppvOut)
        *ppvOut = NULL;
    return E_NOINTERFACE;
}

HRESULT WINAPI CInternetFolder::CompareIDs(LPARAM lParam, PCUIDLIST_RELATIVE pidl1, PCUIDLIST_RELATIVE pidl2)
{
    const WCHAR *psz1, *psz2;
    UINT cch1, cch2;
    if (!GetUrlOfItem(pidl1, &psz1, &cch1) || !GetUrlOfItem(pidl2, &psz2, &cch2))
        return E_INVALIDARG;
    int cmp = CompareStringW(LOCALE_INVARIANT, NORM_IGNORECASE, psz1, cch1, psz2, cch2) - CSTR_EQUAL;
    return MAKE_COMPARE_HRESULT(cmp);
}

HRESULT WINAPI CInternetFolder::CreateViewObject(HWND hwndOwner, REFIID riid, LPVOID *ppvOut)
{
    if (ppvOut)
        *ppvOut = NULL;
    return E_NOINTERFACE;
}

HRESULT WINAPI CInternetFolder::GetAttributesOf(UINT cidl, PCUITEMID_CHILD_ARRAY apidl, DWORD *rgfInOut)
{
    if (!rgfInOut || !cidl || !apidl)
        return E_INVALIDARG;

    DWORD dwWanted = *rgfInOut ? *rgfInOut : ~0UL;
    DWORD dwResult = dwWanted;
    for (UINT i = 0; i < cidl; ++i)
    {
        const WCHAR *psz;
        UINT cch;
        if (!GetUrlOfItem(apidl[i], &psz, &cch))
            return E_INVALIDARG;

        UINT cchScheme = 0;
        while (cchScheme < cch && psz[cchScheme] != L':')
            ++cchScheme;
        DWORD dwItem = SFGAO_CANLINK | SFGAO_BROWSABLE;
        if (IsScheme(psz, cchScheme, L"http") || IsScheme(psz, cchScheme, L"https") ||
            IsScheme(psz, cchScheme, L"mailto") || IsScheme(psz, cchScheme, L"javascript"))
        {
            dwItem |= SFGAO_STREAM;
        }
        dwResult &= dwItem;
    }
    *rgfInOut = dwResult & ~SFGAO_VALIDATE;
    return S_OK;
}

HRESULT WINAPI CInternetFolder::GetUIObjectOf(HWND hwndOwner, UINT cidl, PCUITEMID_CHILD_ARRAY apidl, REFIID riid, UINT *prgfInOut, LPVOID *ppvOut)
{
    if (ppvOut)
        *ppvOut = NULL;
    return E_NOINTERFACE;
}

HRESULT WINAPI CInternetFolder::GetDisplayNameOf(PCUITEMID_CHILD pidl, DWORD dwFlags, LPSTRRET strRet)
{
    if (!strRet)
        return E_INVALIDARG;

    const WCHAR *psz;
    UINT cch;
    if (!GetUrlOfItem(pidl, &psz, &cch))
        return E_INVALIDARG;

    // Every kind of name of an item is the URL
    WCHAR *pszOut = (WCHAR *)CoTaskMemAlloc((cch + 1) * sizeof(WCHAR));
    if (!pszOut)
        return E_OUTOFMEMORY;
    CopyMemory(pszOut, psz, cch * sizeof(WCHAR));
    pszOut[cch] = UNICODE_NULL;
    strRet->uType = STRRET_WSTR;
    strRet->pOleStr = pszOut;
    return S_OK;
}

HRESULT WINAPI CInternetFolder::SetNameOf(HWND hwndOwner, PCUITEMID_CHILD pidl, LPCOLESTR lpName, DWORD dwFlags, PITEMID_CHILD *pPidlOut)
{
    return E_NOTIMPL;
}

HRESULT WINAPI CInternetFolder::GetClassID(CLSID *lpClassId)
{
    if (!lpClassId)
        return E_INVALIDARG;
    *lpClassId = CLSID_Internet;
    return S_OK;
}

HRESULT WINAPI CInternetFolder::Initialize(PCIDLIST_ABSOLUTE pidl)
{
    if (m_pidlRoot)
    {
        SHFree(m_pidlRoot);
        m_pidlRoot = NULL;
    }
    if (pidl)
        m_pidlRoot = ILClone(pidl);
    return S_OK;
}
