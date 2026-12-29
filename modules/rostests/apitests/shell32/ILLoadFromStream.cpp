/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     ILLoadFromStream when the memory for the list cannot be allocated
 * COPYRIGHT:   Copyright 2026 Tomas Srnka (tomas.srnka@gmail.com)
 */

#include "shelltest.h"

typedef HRESULT (WINAPI *FN_ILLoadFromStream)(IStream *, LPITEMIDLIST *);

/* A size that no other allocation during the call has */
#define LIST_SIZE 30011

/* Fails every allocation of LIST_SIZE bytes and passes everything else through */
class CFailingSpy : public IMallocSpy
{
public:
    UINT m_Failed;

    CFailingSpy() : m_Failed(0) { }

    STDMETHODIMP QueryInterface(REFIID riid, void **ppv)
    {
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IMallocSpy))
        {
            *ppv = static_cast<IMallocSpy *>(this);
            return S_OK;
        }
        *ppv = NULL;
        return E_NOINTERFACE;
    }
    STDMETHODIMP_(ULONG) AddRef() { return 2; }
    STDMETHODIMP_(ULONG) Release() { return 1; }

    STDMETHODIMP_(SIZE_T) PreAlloc(SIZE_T cb)
    {
        if (cb != LIST_SIZE)
            return cb;
        m_Failed++;
        return 0;
    }
    STDMETHODIMP_(void *) PostAlloc(void *p) { return p; }
    STDMETHODIMP_(void *) PreFree(void *p, BOOL) { return p; }
    STDMETHODIMP_(void) PostFree(BOOL) { }
    STDMETHODIMP_(SIZE_T) PreRealloc(void *p, SIZE_T cb, void **pp, BOOL) { *pp = p; return cb; }
    STDMETHODIMP_(void *) PostRealloc(void *p, BOOL) { return p; }
    STDMETHODIMP_(void *) PreGetSize(void *p, BOOL) { return p; }
    STDMETHODIMP_(SIZE_T) PostGetSize(SIZE_T cb, BOOL) { return cb; }
    STDMETHODIMP_(void *) PreDidAlloc(void *p, BOOL) { return p; }
    STDMETHODIMP_(int) PostDidAlloc(void *, BOOL, int ret) { return ret; }
    STDMETHODIMP_(void) PreHeapMinimize() { }
    STDMETHODIMP_(void) PostHeapMinimize() { }
};

START_TEST(ILLoadFromStream)
{
    /* The stored form: the size, then one item and the terminator */
    static BYTE data[sizeof(WORD) + LIST_SIZE];
    FN_ILLoadFromStream pILLoadFromStream;
    CFailingSpy spy;
    IStream *stream = NULL;
    LPITEMIDLIST pidl;
    LARGE_INTEGER zero = { { 0 } };
    HRESULT hr;

    pILLoadFromStream = (FN_ILLoadFromStream)GetProcAddress(GetModuleHandleW(L"shell32.dll"), (LPCSTR)26);
    if (!pILLoadFromStream)
    {
        skip("no ILLoadFromStream\n");
        return;
    }

    *(WORD *)data = LIST_SIZE;
    *(WORD *)(data + sizeof(WORD)) = LIST_SIZE - sizeof(WORD);

    CoInitialize(NULL);
    hr = CreateStreamOnHGlobal(NULL, TRUE, &stream);
    ok(hr == S_OK, "CreateStreamOnHGlobal: 0x%lx\n", hr);
    if (FAILED(hr))
        return;
    stream->Write(data, sizeof(data), NULL);

    stream->Seek(zero, STREAM_SEEK_SET, NULL);
    pidl = NULL;
    hr = pILLoadFromStream(stream, &pidl);
    ok(hr == S_OK && pidl != NULL, "0x%lx, %p\n", hr, pidl);
    CoTaskMemFree(pidl);

    stream->Seek(zero, STREAM_SEEK_SET, NULL);
    hr = CoRegisterMallocSpy(&spy);
    ok(hr == S_OK, "CoRegisterMallocSpy: 0x%lx\n", hr);
    if (hr == S_OK)
    {
        pidl = NULL;
        hr = pILLoadFromStream(stream, &pidl);
        CoRevokeMallocSpy();
        ok(spy.m_Failed == 1, "%u allocations failed\n", spy.m_Failed);
        ok(FAILED(hr), "0x%lx\n", hr);
        ok(pidl == NULL, "%p\n", pidl);
    }

    stream->Release();
    CoUninitialize();
}
