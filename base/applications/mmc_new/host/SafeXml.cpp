/*
 * PROJECT:     ReactOS Management Console
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Reading console files: an XML parser that refuses DTDs and external entities
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "hostpch.h"

/* Not linked from the uuid library: both values are the ones declared in this tree's sdk/include/psdk/msxml2.idl
   (interface IXMLDOMDocument2, coclass DOMDocument30) and checked against it */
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

/*
 * Loads the file into the document from the bytes that were read: the size is taken from the handle that is read (not from
 * the name, which may name another file by the time the parser opens it), and nothing past the limit is read.
 */
HRESULT
LoadDomFromFile(IXMLDOMDocument *pDocument, PCWSTR pszFileName, VARIANT_BOOL *pSuccess)
{
    if (pDocument == NULL || pszFileName == NULL || pSuccess == NULL)
        return E_POINTER;

    *pSuccess = VARIANT_FALSE;

    HANDLE hFile = CreateFileW(pszFileName, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return HRESULT_FROM_WIN32(GetLastError());

    LARGE_INTEGER Size;
    if (!GetFileSizeEx(hFile, &Size))
    {
        HRESULT hrSize = HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(hFile);
        return hrSize;
    }
    if (Size.QuadPart > MMC_MAX_FILE_BYTES)
    {
        CloseHandle(hFile);
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }

    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (SIZE_T)Size.QuadPart + 1);
    if (hMem == NULL)
    {
        CloseHandle(hFile);
        return E_OUTOFMEMORY;
    }

    /* the file may grow while it is read: one byte more than the size says is enough to notice */
    BYTE *pData = (BYTE *)GlobalLock(hMem);
    DWORD Read = 0;
    BOOL bRead = ReadFile(hFile, pData, (DWORD)Size.QuadPart + 1, &Read, NULL);
    DWORD ReadError = GetLastError();
    GlobalUnlock(hMem);
    CloseHandle(hFile);

    if (!bRead)
    {
        GlobalFree(hMem);
        return HRESULT_FROM_WIN32(ReadError);
    }
    if ((ULONGLONG)Read > (ULONGLONG)Size.QuadPart)
    {
        GlobalFree(hMem);
        return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    }

    /* the stream takes the memory (and frees it) */
    IStream *pStream = NULL;
    HRESULT hr = CreateStreamOnHGlobal(hMem, TRUE, &pStream);
    if (FAILED(hr))
    {
        GlobalFree(hMem);
        return hr;
    }

    /* the stream is as long as the allocation: cut it to what was read */
    ULARGE_INTEGER Length;
    Length.QuadPart = Read;
    pStream->SetSize(Length);

    VARIANT Source;
    VariantInit(&Source);
    V_VT(&Source) = VT_UNKNOWN;
    V_UNKNOWN(&Source) = pStream;       /* not cleared: the reference is ours */
    hr = pDocument->load(Source, pSuccess);
    pStream->Release();
    return hr;
}

HRESULT
LoadHardenedDom(PCWSTR pszFileName, IXMLDOMDocument **ppDocument)
{
    if (ppDocument == NULL)
        return E_POINTER;

    *ppDocument = NULL;

    IXMLDOMDocument *pDocument = NULL;
    HRESULT hr = CreateHardenedDom(&pDocument);
    if (FAILED(hr))
        return hr;

    VARIANT_BOOL Success = VARIANT_FALSE;
    hr = LoadDomFromFile(pDocument, pszFileName, &Success);
    if (FAILED(hr) || Success != VARIANT_TRUE)
    {
        pDocument->Release();
        return FAILED(hr) ? hr : E_FAIL;
    }

    *ppDocument = pDocument;
    return S_OK;
}
