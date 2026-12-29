/*
 * PROJECT:     ReactOS shell32
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     SHGetPropertyStoreForWindow
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"
#include <propsys.h>
#include <propvarutil.h>
#include <float.h>
#include <locale.h>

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

/* The types of properties: a value comes back in the type of its property */
#define FMTID_APP_USER_MODEL { 0x9f4c2855, 0x9f79, 0x4b39, { 0xa8, 0xd0, 0xe1, 0xd4, 0x2d, 0xe1, 0xd5, 0xf3 } }
#define FMTID_SUMMARY { 0xf29f85e0, 0x4ff9, 0x1068, { 0xab, 0x91, 0x08, 0x00, 0x2b, 0x27, 0xb3, 0xd9 } }
#define FMTID_STORAGE { 0xb725f130, 0x47ef, 0x101a, { 0xa5, 0xf1, 0x02, 0x60, 0x8c, 0x9e, 0xeb, 0xac } }
#define VT_NO_TEXT VT_BLOB /* a text is never a value of this property */
struct PROPERTYTYPE
{
    PROPERTYKEY Key;
    VARTYPE vt;
    ULONG First, Last; /* the numbers it can have; 0 and 0: all */
};
static const PROPERTYTYPE s_Properties[] =
{
    { { FMTID_APP_USER_MODEL, 2 }, VT_LPWSTR },  /* System.AppUserModel.RelaunchCommand */
    { { FMTID_APP_USER_MODEL, 3 }, VT_LPWSTR },  /* System.AppUserModel.RelaunchIconResource */
    { { FMTID_APP_USER_MODEL, 4 }, VT_LPWSTR },  /* System.AppUserModel.RelaunchDisplayNameResource */
    { { FMTID_APP_USER_MODEL, 5 }, VT_LPWSTR },  /* System.AppUserModel.ID */
    { { FMTID_APP_USER_MODEL, 6 }, VT_BOOL },    /* System.AppUserModel.IsDestListSeparator */
    { { FMTID_APP_USER_MODEL, 7 }, VT_BOOL },
    { { FMTID_APP_USER_MODEL, 8 }, VT_BOOL },    /* System.AppUserModel.ExcludeFromShowInNewInstall */
    { { FMTID_APP_USER_MODEL, 9 }, VT_BOOL },    /* System.AppUserModel.PreventPinning */
    { { FMTID_APP_USER_MODEL, 10 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 11 }, VT_BOOL },
    { { FMTID_APP_USER_MODEL, 12 }, VT_UI4, 0, 2 }, /* System.AppUserModel.StartPinOption */
    { { FMTID_APP_USER_MODEL, 13 }, VT_R8 },
    { { FMTID_APP_USER_MODEL, 14 }, VT_UI4 },
    { { FMTID_APP_USER_MODEL, 15 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 16 }, VT_UI4 },
    { { FMTID_APP_USER_MODEL, 17 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 18 }, VT_UI4 },
    { { FMTID_APP_USER_MODEL, 19 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 20 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 21 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 22 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 23 }, VT_BOOL },
    { { FMTID_APP_USER_MODEL, 25 }, VT_UI4 },
    { { FMTID_APP_USER_MODEL, 26 }, VT_NO_TEXT },
    { { FMTID_APP_USER_MODEL, 27 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 28 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 29 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 30 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 31 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 32 }, VT_NO_TEXT },
    { { FMTID_APP_USER_MODEL, 33 }, VT_VECTOR | VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 34 }, VT_LPWSTR },
    { { FMTID_APP_USER_MODEL, 35 }, VT_BOOL },
    { { FMTID_SUMMARY, 2 }, VT_LPWSTR },             /* System.Title */
    { { FMTID_SUMMARY, 4 }, VT_VECTOR | VT_LPWSTR }, /* System.Author */
    { { FMTID_SUMMARY, 5 }, VT_VECTOR | VT_LPWSTR }, /* System.Keywords */
    { { FMTID_SUMMARY, 6 }, VT_LPWSTR },             /* System.Comment */
    { { FMTID_STORAGE, 12 }, VT_UI8 },               /* System.Size */
    { { FMTID_STORAGE, 13 }, VT_UI4 },               /* System.FileAttributes */
    { { { 0xef884c5b, 0x2bfe, 0x41bb, { 0xaa, 0xe5, 0x76, 0xee, 0xdf, 0x4f, 0x99, 0x02 } }, 100 }, VT_BOOL }, /* System.IsShared */
    { { { 0x14b81da1, 0x0135, 0x4d31, { 0x96, 0xd9, 0x6c, 0xbf, 0xc9, 0x67, 0x1a, 0x99 } }, 33434 }, VT_R8 }, /* System.Photo.ExposureTime */
    { { { 0x64440492, 0x4c8b, 0x11d1, { 0x8b, 0x70, 0x08, 0x00, 0x36, 0xb1, 0x1a, 0x03 } }, 9 }, VT_UI4, 1, 99 }, /* System.Rating */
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

/* pTexts: with null pointers for texts that are not there. The result is to be freed with CoTaskMemFree. */
static HRESULT
WndPropStore_JoinTexts(PWSTR const *pTexts, ULONG cTexts, PWSTR *ppszText)
{
    static const WCHAR szSeparator[] = L"; ";
    SIZE_T cch = 0;

    for (ULONG i = 0; i < cTexts; ++i)
    {
        if (!pTexts[i])
            return E_INVALIDARG;
        if (i)
            cch += _countof(szSeparator) - 1;
        cch += wcsnlen(pTexts[i], MAX_PATH);
        if (cch >= MAX_PATH)
            return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    }
    ++cch;

    PWSTR pszText = (PWSTR)CoTaskMemAlloc(cch * sizeof(WCHAR));
    if (!pszText)
        return E_OUTOFMEMORY;
    *pszText = UNICODE_NULL;
    for (ULONG i = 0; i < cTexts; ++i)
    {
        if (i)
            StringCchCatW(pszText, cch, szSeparator);
        StringCchCatW(pszText, cch, pTexts[i]);
    }
    *ppszText = pszText;
    return S_OK;
}

static HRESULT
WndPropStore_TimeToText(const SYSTEMTIME &Time, PWSTR *ppszText)
{
    WCHAR szText[40];

    StringCchPrintfW(szText, _countof(szText), L"%04u/%02u/%02u:%02u:%02u:%02u.%03u",
                     Time.wYear, Time.wMonth, Time.wDay, Time.wHour, Time.wMinute, Time.wSecond, Time.wMilliseconds);
    return SHStrDupW(szText, ppszText);
}

static HRESULT
WndPropStore_NumberToText(REFPROPVARIANT propvar, PWSTR *ppszText)
{
    /* A number has the same place in a PROPVARIANT and in a VARIANT */
    CComVariant Number, Text;
    HRESULT hr = VariantCopy(&Number, reinterpret_cast<const VARIANT *>(&propvar));
    if (SUCCEEDED(hr) && propvar.vt == VT_R4)
        hr = VariantChangeType(&Number, &Number, 0, VT_R8);
    if (SUCCEEDED(hr))
        hr = VariantChangeTypeEx(&Text, &Number, LOCALE_INVARIANT, 0, VT_BSTR);
    if (FAILED(hr))
        return hr;

    /* The text has 15 digits at most. If that is another number, all digits are written. */
    if (V_VT(&Number) == VT_R8 && _finite(V_R8(&Number)))
    {
        _locale_t Locale = _create_locale(LC_ALL, "C");
        if (!Locale)
            return E_OUTOFMEMORY;
        WCHAR szText[40];
        BOOL bSame = _wcstod_l(V_BSTR(&Text), NULL, Locale) == V_R8(&Number);
        if (!bSame)
            _snwprintf_l(szText, _countof(szText), L"%.18g", Locale, V_R8(&Number));
        _free_locale(Locale);
        if (!bSame)
            return SHStrDupW(szText, ppszText);
    }

    /* An exponent has two digits if they are enough: 1E+20 */
    PWSTR pszExponent = wcschr(V_BSTR(&Text), L'E');
    if (pszExponent && pszExponent[1] && pszExponent[2] == L'0' && wcslen(pszExponent) == 5)
        MoveMemory(pszExponent + 2, pszExponent + 3, 3 * sizeof(WCHAR));
    return SHStrDupW(V_BSTR(&Text), ppszText);
}

static HRESULT
WndPropStore_NumbersToText(REFPROPVARIANT propvar, PWSTR *ppszText)
{
    PWSTR Texts[MAX_PATH / 3 + 1]; /* one digit and a separator for each */
    ULONG cTexts = 0;
    HRESULT hr = S_OK;

    /* The count and the pointer have the same place for every type */
    if (propvar.cal.cElems && !propvar.cal.pElems)
        return E_INVALIDARG;
    if (propvar.cal.cElems > _countof(Texts))
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);

    while (cTexts < propvar.cal.cElems)
    {
        PROPVARIANT Number;
        PropVariantInit(&Number);
        Number.vt = propvar.vt & ~VT_VECTOR;
        switch (Number.vt)
        {
            case VT_UI1:
                Number.bVal = propvar.caub.pElems[cTexts];
                break;
            case VT_I4:
                Number.lVal = propvar.cal.pElems[cTexts];
                break;
            case VT_BOOL:
                Number.boolVal = propvar.cabool.pElems[cTexts];
                break;
            case VT_R8:
                Number.dblVal = propvar.cadbl.pElems[cTexts];
                break;
        }
        hr = WndPropStore_NumberToText(Number, &Texts[cTexts]);
        if (FAILED(hr))
            break;
        ++cTexts;
    }
    if (SUCCEEDED(hr))
        hr = WndPropStore_JoinTexts(Texts, cTexts, ppszText);
    while (cTexts)
        CoTaskMemFree(Texts[--cTexts]);
    return hr;
}

/* The text of a value, to be freed with CoTaskMemFree */
static HRESULT
WndPropStore_ToText(REFPROPVARIANT propvar, PWSTR *ppszText)
{
    SYSTEMTIME Time;

    *ppszText = NULL;
    switch (propvar.vt)
    {
        case VT_I1: case VT_UI1: case VT_I2: case VT_UI2: case VT_I4: case VT_UI4: case VT_I8: case VT_UI8:
        case VT_INT: case VT_UINT: case VT_BOOL: case VT_R4: case VT_R8:
            return WndPropStore_NumberToText(propvar, ppszText);

        case VT_VECTOR | VT_UI1: case VT_VECTOR | VT_I4: case VT_VECTOR | VT_BOOL: case VT_VECTOR | VT_R8:
            return WndPropStore_NumbersToText(propvar, ppszText);

        case VT_FILETIME:
            if (!FileTimeToSystemTime(&propvar.filetime, &Time))
                return E_INVALIDARG;
            return WndPropStore_TimeToText(Time, ppszText);

        case VT_DATE:
            if (!VariantTimeToSystemTime(propvar.date, &Time))
                return E_INVALIDARG;
            return WndPropStore_TimeToText(Time, ppszText);

        case VT_VECTOR | VT_LPWSTR:
            if (propvar.calpwstr.cElems && !propvar.calpwstr.pElems)
                return E_INVALIDARG;
            return WndPropStore_JoinTexts(propvar.calpwstr.pElems, propvar.calpwstr.cElems, ppszText);

        case VT_CY: case VT_ERROR: case VT_UNKNOWN:
            return TYPE_E_TYPEMISMATCH;

        case VT_DECIMAL:
            return E_INVALIDARG;

        default:
            return PropVariantToStringAlloc(propvar, ppszText);
    }
}

/* Cuts a text at the semicolons; the texts come without blanks around them, and empty ones are left out */
static HRESULT
WndPropStore_SplitText(PCWSTR pszText, CALPWSTR *pTexts)
{
    ULONG cTexts = 1;

    for (PCWSTR pch = pszText; *pch; ++pch)
        cTexts += (*pch == L';');
    pTexts->cElems = 0;
    pTexts->pElems = (LPWSTR *)CoTaskMemAlloc(cTexts * sizeof(LPWSTR));
    if (!pTexts->pElems)
        return E_OUTOFMEMORY;

    for (;;)
    {
        SIZE_T cch = wcscspn(pszText, L";");
        PCWSTR pszNext = pszText + cch;
        while (cch && *pszText == L' ')
            ++pszText, --cch;
        while (cch && pszText[cch - 1] == L' ')
            --cch;
        if (cch)
        {
            PWSTR pszCopy = (PWSTR)CoTaskMemAlloc((cch + 1) * sizeof(WCHAR));
            if (!pszCopy)
            {
                while (pTexts->cElems)
                    CoTaskMemFree(pTexts->pElems[--pTexts->cElems]);
                CoTaskMemFree(pTexts->pElems);
                return E_OUTOFMEMORY;
            }
            CopyMemory(pszCopy, pszText, cch * sizeof(WCHAR));
            pszCopy[cch] = UNICODE_NULL;
            pTexts->pElems[pTexts->cElems++] = pszCopy;
        }
        if (!*pszNext)
            return S_OK;
        pszText = pszNext + 1;
    }
}

/* Decimal, 0x10 or 010; blanks and a plus can be before the number, and nothing after it */
static BOOL
WndPropStore_ToNumber(PCWSTR pszText, ULONGLONG Max, ULONGLONG *pNumber)
{
    PWSTR pszEnd;

    if (wcschr(pszText, L'-'))
        return FALSE;
    errno = 0;
    *pNumber = _wcstoui64(pszText, &pszEnd, 0);
    return pszEnd != pszText && !*pszEnd && errno != ERANGE && *pNumber <= Max;
}

/* Gives a text the type of its property. S_FALSE: it stays a text, because nobody knows the type. */
static HRESULT
WndPropStore_FromText(REFPROPERTYKEY key, PCWSTR pszText, PROPVARIANT *pValue)
{
    const PROPERTYTYPE *pType = NULL;
    ULONG_PTR Token;
    ULONGLONG Number;
    HRESULT hr;

    /* The types are known in a thread that uses COM only */
    if (SUCCEEDED(CoGetContextToken(&Token)))
    {
        for (ULONG i = 0; i < _countof(s_Properties) && !pType; ++i)
        {
            if (s_Properties[i].Key.pid == key.pid && s_Properties[i].Key.fmtid == key.fmtid)
                pType = &s_Properties[i];
        }
    }

    switch (pType ? pType->vt : VT_EMPTY)
    {
        case VT_EMPTY:
        case VT_LPWSTR:
        {
            hr = SHStrDupW(pszText, &pValue->pwszVal);
            if (FAILED(hr))
                return hr;
            pValue->vt = VT_LPWSTR;
            if (!pType)
                return S_FALSE;

            /* Blanks at the end are not part of the value */
            SIZE_T cch = wcslen(pszText), cchOld = cch;
            while (cch && pszText[cch - 1] == L' ')
                --cch;
            if (!cch || cch == cchOld)
                return S_OK;
            pValue->pwszVal[cch] = UNICODE_NULL;
            return INPLACE_S_TRUNCATED;
        }

        case VT_VECTOR | VT_LPWSTR:
            hr = WndPropStore_SplitText(pszText, &pValue->calpwstr);
            if (FAILED(hr))
                return hr;
            break;

        case VT_BOOL:
        case VT_R8:
        {
            CComVariant Text(pszText), Value;
            if (V_VT(&Text) != VT_BSTR)
                return E_OUTOFMEMORY;
            hr = VariantChangeTypeEx(&Value, &Text, LOCALE_INVARIANT, 0, pType->vt);
            if (FAILED(hr))
                return hr == E_OUTOFMEMORY ? hr : TYPE_E_TYPEMISMATCH;
            if (pType->vt == VT_BOOL)
                pValue->boolVal = V_BOOL(&Value);
            else
                pValue->dblVal = V_R8(&Value);
            break;
        }

        case VT_UI4:
        case VT_UI8:
            if (!WndPropStore_ToNumber(pszText, pType->vt == VT_UI4 ? MAXULONG : MAXULONGLONG, &Number))
                return TYPE_E_TYPEMISMATCH;
            if (pType->Last && (Number < pType->First || Number > pType->Last))
                return INPLACE_S_TRUNCATED;
            if (pType->vt == VT_UI4)
                pValue->ulVal = (ULONG)Number;
            else
                pValue->uhVal.QuadPart = Number;
            break;

        default:
            return E_INVALIDARG;
    }
    pValue->vt = pType->vt;
    return S_OK;
}

class CWindowPropertyStore : public IPropertyStore
{
    LONG m_cRefs;
    HWND m_hwnd;

    /* A number that is no atom comes from another program */
    static BOOL IsAtom(HANDLE hData)
    {
        return hData && (ULONG_PTR)hData <= MAXWORD;
    }

    static void DeleteAtom(HANDLE hData)
    {
        if (IsAtom(hData))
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
        if (!IsAtom(hData) || !GlobalGetAtomNameW((ATOM)(ULONG_PTR)hData, szText, _countof(szText)))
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
