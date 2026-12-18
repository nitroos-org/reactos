/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reading console files: an XML parser that refuses DTDs and external entities
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "hostpch.h"

/* Not in the uuid library: the value of IXMLDOMDocument2 is the one declared in msxml2.idl, the class is DOMDocument30 */
static const CLSID g_ClsidDomDocument30 = { 0xf5078f32, 0xc551, 0x11d3, { 0x89, 0xb9, 0x00, 0x00, 0xf8, 0x1f, 0xe2, 0x21 } };
static const GUID g_IidXmlDocument2 = { 0x2933bf95, 0x7b36, 0x11d2, { 0xb2, 0x0e, 0x00, 0xc0, 0x4f, 0x98, 0x3e, 0x60 } };

HRESULT
CreateHardenedDom(IXMLDOMDocument **ppDocument)
{
    if (ppDocument == NULL)
        return E_POINTER;

    *ppDocument = NULL;

    IXMLDOMDocument *pDocument = NULL;
    HRESULT hr = CoCreateInstance(g_ClsidDomDocument30, NULL, CLSCTX_INPROC_SERVER, IID_IXMLDOMDocument,
                                  (void **)&pDocument);
    if (FAILED(hr))
        return hr;

    IXMLDOMDocument2 *pDocument2 = NULL;
    hr = pDocument->QueryInterface(g_IidXmlDocument2, (void **)&pDocument2);
    if (SUCCEEDED(hr))
    {
        BSTR bstrName = SysAllocString(L"ProhibitDTD");
        VARIANT Value;

        if (bstrName == NULL)
            hr = E_OUTOFMEMORY;
        else
        {
            VariantInit(&Value);
            V_VT(&Value) = VT_BOOL;
            V_BOOL(&Value) = VARIANT_TRUE;
            hr = pDocument2->setProperty(bstrName, Value);
            SysFreeString(bstrName);
        }
        pDocument2->Release();
    }

    if (SUCCEEDED(hr))
        hr = pDocument->put_async(VARIANT_FALSE);
    if (SUCCEEDED(hr))
        hr = pDocument->put_validateOnParse(VARIANT_FALSE);
    if (SUCCEEDED(hr))
        hr = pDocument->put_resolveExternals(VARIANT_FALSE);
    if (SUCCEEDED(hr))
        hr = pDocument->put_preserveWhiteSpace(VARIANT_TRUE);

    if (FAILED(hr))
    {
        pDocument->Release();
        return hr;
    }

    *ppDocument = pDocument;
    return S_OK;
}

HRESULT
CheckConsoleFileSize(PCWSTR pszFileName)
{
    WIN32_FILE_ATTRIBUTE_DATA Data;

    if (pszFileName == NULL)
        return E_POINTER;

    if (!GetFileAttributesExW(pszFileName, GetFileExInfoStandard, &Data))
        return HRESULT_FROM_WIN32(GetLastError());

    ULONGLONG Size = ((ULONGLONG)Data.nFileSizeHigh << 32) | Data.nFileSizeLow;
    if (Size > MMC_MAX_FILE_BYTES)
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);

    return S_OK;
}

HRESULT
LoadHardenedDom(PCWSTR pszFileName, IXMLDOMDocument **ppDocument)
{
    if (ppDocument == NULL)
        return E_POINTER;

    *ppDocument = NULL;

    HRESULT hr = CheckConsoleFileSize(pszFileName);
    if (FAILED(hr))
        return hr;

    IXMLDOMDocument *pDocument = NULL;
    hr = CreateHardenedDom(&pDocument);
    if (FAILED(hr))
        return hr;

    VARIANT Name;
    VARIANT_BOOL Success = VARIANT_FALSE;

    VariantInit(&Name);
    V_VT(&Name) = VT_BSTR;
    V_BSTR(&Name) = SysAllocString(pszFileName);
    if (V_BSTR(&Name) == NULL)
    {
        pDocument->Release();
        return E_OUTOFMEMORY;
    }

    hr = pDocument->load(Name, &Success);
    VariantClear(&Name);

    if (FAILED(hr) || Success != VARIANT_TRUE)
    {
        pDocument->Release();
        return FAILED(hr) ? hr : E_FAIL;
    }

    *ppDocument = pDocument;
    return S_OK;
}
