/*
 * PROJECT:     ReactOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SHGetPropertyStoreForWindow
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <propsys.h>
#include <propvarutil.h>

WINE_DEFAULT_DEBUG_CHANNEL(shell);

/*
 * Each value is a window property: its name holds the key, its data is a global atom with the text
 * of the value, or VALUE_NULL. So every process sees the values, and nothing but the window itself
 * keeps them. An atom has the spelling of the program that added the text first, and "#7" is the
 * atom 7: a text can come back in another spelling, and the caller is not told.
 *
 * Do not trust the values: every process that can use the window handle can set, change and remove
 * them, whatever its rights are. Who may have written them has to be checked before a command is run
 * or a file is loaded that they name.
 *
 * The atoms stay when a window is destroyed; only setting a value again or taking it away (VT_EMPTY)
 * deletes its atom. All processes of the session share the room for global atoms, so a program should
 * take the values away before it destroys the window.
 */
#define MAX_ATOM_TEXT 255
#define VALUE_NULL ((HANDLE)(ULONG_PTR)0x10000) /* no atom has this number */
static const WCHAR s_szPrefix[] = L"ShellWindowValue:";
#define PREFIX_LENGTH (_countof(s_szPrefix) - 1)

/* The types of properties, as documented: a value comes back in the type of its property */
#define FMTID_APP_USER_MODEL { 0x9f4c2855, 0x9f79, 0x4b39, { 0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3 } }
#define FMTID_SUMMARY { 0xf29f85e0, 0x4ff9, 0x1068, { 0xab, 0x91, 0x08, 0x00, 0x2b, 0x27, 0xb3, 0xd9 } }
static const struct
{
    PROPERTYKEY Key;
    VARTYPE vt;
    ULONG Last; /* the last number of an enumeration, or 0 */
} s_Properties[] =
{
    { { FMTID_APP_USER_MODEL, 2 }, VT_LPWSTR },  /* System.AppUserModel.RelaunchCommand */
    { { FMTID_APP_USER_MODEL, 3 }, VT_LPWSTR },  /* System.AppUserModel.RelaunchIconResource */
    { { FMTID_APP_USER_MODEL, 4 }, VT_LPWSTR },  /* System.AppUserModel.RelaunchDisplayNameResource */
    { { FMTID_APP_USER_MODEL, 5 }, VT_LPWSTR },  /* System.AppUserModel.ID */
    { { FMTID_APP_USER_MODEL, 6 }, VT_BOOL },    /* System.AppUserModel.IsDestListSeparator */
    { { FMTID_APP_USER_MODEL, 8 }, VT_BOOL },    /* System.AppUserModel.ExcludeFromShowInNewInstall */
    { { FMTID_APP_USER_MODEL, 9 }, VT_BOOL },    /* System.AppUserModel.PreventPinning */
    { { FMTID_APP_USER_MODEL, 12 }, VT_UI4, 2 }, /* System.AppUserModel.StartPinOption */
    { { FMTID_SUMMARY, 2 }, VT_LPWSTR },         /* System.Title */
    { { FMTID_SUMMARY, 4 }, VT_VECTOR | VT_LPWSTR }, /* System.Author */
    { { { 0x64440492, 0x4c8b, 0x11d1, { 0x8b, 0x70, 0x08, 0x00, 0x36, 0xb1, 0x1a, 0x03 } }, 9 }, VT_UI4 }, /* System.Rating */
};

struct WINDOWVALUES
{
    DWORD Count;
    DWORD Wanted;
    PROPERTYKEY *pKey;
};

static BOOL CALLBACK
WndPropStore_EnumProc(HWND hwnd, LPWSTR pszName, HANDLE hData, ULONG_PTR lParam)
{
    WINDOWVALUES *pValues = (WINDOWVALUES *)lParam;
    PROPERTYKEY key;

    if (IS_INTRESOURCE(pszName) || wcsncmp(pszName, s_szPrefix, PREFIX_LENGTH) ||
        FAILED(PSPropertyKeyFromString(pszName + PREFIX_LENGTH, &key)))
    {
        return TRUE;
    }
    if (pValues->pKey && pValues->Count == pValues->Wanted)
        *pValues->pKey = key;
    pValues->Count++;
    return TRUE;
}

/* Returns the number of values; the key at the index if asked for */
static DWORD
WndPropStore_Enum(HWND hwnd, DWORD Index, PROPERTYKEY *pKey)
{
    WINDOWVALUES Values = { 0, Index, pKey };
    EnumPropsExW(hwnd, WndPropStore_EnumProc, (LPARAM)&Values);
    return Values.Count;
}

static HRESULT
WndPropStore_GetName(REFPROPERTYKEY key, WCHAR (&szName)[PREFIX_LENGTH + PKEYSTR_MAX])
{
    CopyMemory(szName, s_szPrefix, sizeof(s_szPrefix));
    return PSStringFromPropertyKey(key, szName + PREFIX_LENGTH, PKEYSTR_MAX);
}

static HRESULT
WndPropStore_AddText(PCWSTR pszText, ATOM *pAtom)
{
    if (!*pszText)
        return HRESULT_FROM_WIN32(ERROR_INVALID_NAME);
    if (wcslen(pszText) > MAX_ATOM_TEXT)
        return HRESULT_FROM_WIN32(ERROR_INVALID_PARAMETER);

    SetLastError(ERROR_SUCCESS);
    *pAtom = GlobalAddAtomW(pszText);
    if (*pAtom)
        return S_OK;

    /* A number sign with a number that no atom can have (the atom 0 is not reported as an error), or no room */
    DWORD dwError = GetLastError();
    return dwError ? HRESULT_FROM_WIN32(dwError) : E_INVALIDARG;
}

static HRESULT
WndPropStore_JoinTexts(const CALPWSTR &Texts, PWSTR *ppszText)
{
    static const WCHAR szSeparator[] = L"; ";
    SIZE_T cch = 1;

    for (ULONG i = 0; i < Texts.cElems; ++i)
    {
        if (!Texts.pElems[i])
            return E_INVALIDARG;
        cch += wcslen(Texts.pElems[i]) + _countof(szSeparator) - 1;
    }

    PWSTR pszText = (PWSTR)CoTaskMemAlloc(cch * sizeof(WCHAR));
    if (!pszText)
        return E_OUTOFMEMORY;
    *pszText = UNICODE_NULL;
    for (ULONG i = 0; i < Texts.cElems; ++i)
    {
        if (i)
            StringCchCatW(pszText, cch, szSeparator);
        StringCchCatW(pszText, cch, Texts.pElems[i]);
    }
    *ppszText = pszText;
    return S_OK;
}

/* The text of a value, to be freed with CoTaskMemFree */
static HRESULT
WndPropStore_ToText(REFPROPVARIANT propvar, PWSTR *ppszText)
{
    *ppszText = NULL;
    switch (propvar.vt)
    {
        case VT_I1: case VT_UI1: case VT_I2: case VT_UI2: case VT_I4: case VT_UI4: case VT_I8: case VT_UI8:
        case VT_INT: case VT_UINT: case VT_BOOL: case VT_R4: case VT_R8:
        {
            /* These have the same place in a PROPVARIANT and in a VARIANT */
            CComVariant Text;
            HRESULT hr = VariantChangeTypeEx(&Text, reinterpret_cast<const VARIANT *>(&propvar), LOCALE_INVARIANT, 0, VT_BSTR);
            if (FAILED(hr))
                return hr;

            /* An exponent has two digits if they are enough: 1E+20 */
            PWSTR pszExponent = wcschr(V_BSTR(&Text), L'E');
            if (pszExponent && pszExponent[1] && pszExponent[2] == L'0' && wcslen(pszExponent) == 5)
                MoveMemory(pszExponent + 2, pszExponent + 3, 3 * sizeof(WCHAR));
            return SHStrDupW(V_BSTR(&Text), ppszText);
        }

        case VT_FILETIME:
        {
            SYSTEMTIME Time;
            WCHAR szText[40];

            if (!FileTimeToSystemTime(&propvar.filetime, &Time))
                return E_INVALIDARG;
            StringCchPrintfW(szText, _countof(szText), L"%04u/%02u/%02u:%02u:%02u:%02u.%03u",
                             Time.wYear, Time.wMonth, Time.wDay, Time.wHour, Time.wMinute, Time.wSecond, Time.wMilliseconds);
            return SHStrDupW(szText, ppszText);
        }

        case VT_VECTOR | VT_LPWSTR:
            return WndPropStore_JoinTexts(propvar.calpwstr, ppszText);

        default:
            return PropVariantToStringAlloc(propvar, ppszText);
    }
}

/* Gives a text the type of its property. S_FALSE: it stays a text, because nobody knows the type. */
static HRESULT
WndPropStore_FromText(REFPROPERTYKEY key, PCWSTR pszText, PROPVARIANT *pValue)
{
    ULONG_PTR Token;
    ULONG iProperty = 0;
    HRESULT hr;

    while (iProperty < _countof(s_Properties) &&
           (s_Properties[iProperty].Key.pid != key.pid || s_Properties[iProperty].Key.fmtid != key.fmtid))
    {
        ++iProperty;
    }

    /* The types are known in a thread that uses COM only */
    BOOL bKnown = iProperty < _countof(s_Properties) && SUCCEEDED(CoGetContextToken(&Token));
    VARTYPE vt = bKnown ? s_Properties[iProperty].vt : VT_LPWSTR;

    if (vt == VT_LPWSTR || vt == (VT_VECTOR | VT_LPWSTR))
    {
        PWSTR pszCopy;
        hr = SHStrDupW(pszText, &pszCopy);
        if (FAILED(hr))
            return hr;
        if (vt == VT_LPWSTR)
        {
            pValue->pwszVal = pszCopy;
        }
        else
        {
            pValue->calpwstr.pElems = (LPWSTR *)CoTaskMemAlloc(sizeof(LPWSTR));
            if (!pValue->calpwstr.pElems)
            {
                CoTaskMemFree(pszCopy);
                return E_OUTOFMEMORY;
            }
            pValue->calpwstr.pElems[0] = pszCopy;
            pValue->calpwstr.cElems = 1;
        }
        pValue->vt = vt;
        return bKnown ? S_OK : S_FALSE;
    }

    CComVariant Text(pszText), Number;
    hr = VariantChangeTypeEx(&Number, &Text, LOCALE_INVARIANT, 0, vt);
    if (hr == E_OUTOFMEMORY)
        return hr;
    if (FAILED(hr))
        return TYPE_E_TYPEMISMATCH;
    if (vt == VT_BOOL)
    {
        pValue->boolVal = V_BOOL(&Number);
    }
    else
    {
        if (s_Properties[iProperty].Last && V_UI4(&Number) > s_Properties[iProperty].Last)
            return INPLACE_S_TRUNCATED;
        pValue->ulVal = V_UI4(&Number);
    }
    pValue->vt = vt;
    return S_OK;
}

class CWindowPropertyStore : public IPropertyStore
{
    LONG m_cRefs;
    HWND m_hwnd;

    static void DeleteAtom(HANDLE hData)
    {
        if (hData && hData != VALUE_NULL)
            GlobalDeleteAtom((ATOM)(ULONG_PTR)hData);
    }

    void RemoveValue(PCWSTR pszName)
    {
        DeleteAtom(RemovePropW(m_hwnd, pszName));
    }

public:
    CWindowPropertyStore(HWND hwnd) : m_cRefs(1), m_hwnd(hwnd) { }
    virtual ~CWindowPropertyStore() { }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv) override
    {
        if (!ppv)
            return E_POINTER;
        if (riid != IID_IUnknown && riid != IID_IPropertyStore)
        {
            *ppv = NULL;
            return E_NOINTERFACE;
        }
        *ppv = static_cast<IPropertyStore *>(this);
        AddRef();
        return S_OK;
    }

    STDMETHODIMP_(ULONG) AddRef() override
    {
        return InterlockedIncrement(&m_cRefs);
    }

    STDMETHODIMP_(ULONG) Release() override
    {
        ULONG cRefs = InterlockedDecrement(&m_cRefs);
        if (!cRefs)
            delete this;
        return cRefs;
    }

    STDMETHODIMP GetCount(DWORD *pCount) override
    {
        if (!pCount)
            return E_POINTER;
        *pCount = WndPropStore_Enum(m_hwnd, 0, NULL);
        return *pCount ? S_OK : E_FAIL;
    }

    STDMETHODIMP GetAt(DWORD Index, PROPERTYKEY *pKey) override
    {
        if (!pKey)
            return E_POINTER;
        /* The key is left alone when there is none at the index */
        DWORD Count = WndPropStore_Enum(m_hwnd, Index, pKey);
        if (!Count)
            return E_FAIL;
        return Index < Count ? S_OK : E_INVALIDARG;
    }

    STDMETHODIMP GetValue(REFPROPERTYKEY key, PROPVARIANT *pValue) override
    {
        WCHAR szName[PREFIX_LENGTH + PKEYSTR_MAX], szText[MAX_ATOM_TEXT + 1];

        if (!pValue)
            return E_POINTER;
        PropVariantInit(pValue);

        HRESULT hr = WndPropStore_GetName(key, szName);
        if (FAILED(hr))
            return hr;
        HANDLE hData = GetPropW(m_hwnd, szName);
        if (hData == VALUE_NULL)
        {
            pValue->vt = VT_NULL;
            return S_OK;
        }
        if (!hData || !GlobalGetAtomNameW((ATOM)(ULONG_PTR)hData, szText, _countof(szText)))
            return S_OK;
        return WndPropStore_FromText(key, szText, pValue);
    }

    STDMETHODIMP SetValue(REFPROPERTYKEY key, REFPROPVARIANT propvar) override
    {
        WCHAR szName[PREFIX_LENGTH + PKEYSTR_MAX];
        CComHeapPtr<WCHAR> pszText;

        HRESULT hr = WndPropStore_GetName(key, szName);
        if (FAILED(hr))
            return hr;
        if (propvar.vt == VT_EMPTY)
        {
            /* Nothing to do is fine as well, even without the window */
            RemoveValue(szName);
            return S_OK;
        }
        if (!IsWindow(m_hwnd))
            return HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE);
        if (propvar.vt != VT_NULL)
        {
            hr = WndPropStore_ToText(propvar, &pszText);
            if (FAILED(hr))
                return hr;
            if (!pszText)
                return E_INVALIDARG;
            if (wcslen(pszText) >= MAX_PATH)
                return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
        }

        /* From here on the old value goes, even if the new text cannot be kept */
        RemoveValue(szName);

        HANDLE hData = VALUE_NULL;
        if (propvar.vt != VT_NULL)
        {
            ATOM Atom;
            hr = WndPropStore_AddText(pszText, &Atom);
            if (FAILED(hr))
                return hr;
            hData = (HANDLE)(ULONG_PTR)Atom;
        }
        if (!SetPropW(m_hwnd, szName, hData))
        {
            DWORD dwError = GetLastError();
            DeleteAtom(hData);
            return dwError ? HRESULT_FROM_WIN32(dwError) : E_FAIL;
        }
        return S_OK;
    }

    STDMETHODIMP Commit() override
    {
        return S_OK;
    }
};

/*
 * @implemented
 *
 * The taskbar does not read the values.
 */
EXTERN_C HRESULT
WINAPI
SHGetPropertyStoreForWindow(
    _In_ HWND hwnd,
    _In_ REFIID riid,
    _Out_ void **ppv)
{
    if (!ppv)
        return E_POINTER;
    *ppv = NULL;

    /* Any other handle gets a store, also when its window is gone or never was there */
    if (!hwnd)
        return E_INVALIDARG;

    CWindowPropertyStore *pStore = new CWindowPropertyStore(hwnd);
    if (!pStore)
        return E_OUTOFMEMORY;
    HRESULT hr = pStore->QueryInterface(riid, ppv);
    pStore->Release();
    return hr;
}
