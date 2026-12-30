/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     An ITfActiveLanguageProfileNotifySink can be unadvised from the thread manager
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <initguid.h>
#include <objbase.h>
#include <msctf.h>

static LONG sink_refs = 1;

static HRESULT WINAPI sink_QueryInterface(ITfActiveLanguageProfileNotifySink *iface, REFIID iid, void **out)
{
    if (IsEqualGUID(iid, &IID_IUnknown) || IsEqualGUID(iid, &IID_ITfActiveLanguageProfileNotifySink))
    {
        *out = iface;
        InterlockedIncrement(&sink_refs);
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}

static ULONG WINAPI sink_AddRef(ITfActiveLanguageProfileNotifySink *iface)
{
    return InterlockedIncrement(&sink_refs);
}

static ULONG WINAPI sink_Release(ITfActiveLanguageProfileNotifySink *iface)
{
    return InterlockedDecrement(&sink_refs);
}

static HRESULT WINAPI sink_OnActivated(ITfActiveLanguageProfileNotifySink *iface, REFCLSID clsid, REFGUID profile,
                                       BOOL activated)
{
    return S_OK;
}

static ITfActiveLanguageProfileNotifySinkVtbl sink_vtbl =
{
    sink_QueryInterface,
    sink_AddRef,
    sink_Release,
    sink_OnActivated,
};

static ITfActiveLanguageProfileNotifySink sink = { &sink_vtbl };

START_TEST(ActiveLanguageProfileSink)
{
    ITfThreadMgr *manager;
    ITfSource *source;
    DWORD cookie = 0;
    HRESULT hr;

    hr = CoInitialize(NULL);
    ok(SUCCEEDED(hr), "got %#lx\n", hr);

    hr = CoCreateInstance(&CLSID_TF_ThreadMgr, NULL, CLSCTX_INPROC_SERVER, &IID_ITfThreadMgr, (void **)&manager);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (FAILED(hr))
        goto done;

    hr = ITfThreadMgr_QueryInterface(manager, &IID_ITfSource, (void **)&source);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = ITfSource_AdviseSink(source, &IID_ITfActiveLanguageProfileNotifySink, (IUnknown *)&sink, &cookie);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(sink_refs == 2, "got %ld references\n", sink_refs);

        hr = ITfSource_UnadviseSink(source, cookie);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(sink_refs == 1, "got %ld references\n", sink_refs);

        hr = ITfSource_UnadviseSink(source, cookie);
        ok(FAILED(hr), "got %#lx\n", hr);
        ok(sink_refs == 1, "got %ld references\n", sink_refs);

        ITfSource_Release(source);
    }
    ITfThreadMgr_Release(manager);

done:
    CoUninitialize();
}
