/*
 * PROJECT:     ReactOS tests, not part of Wine
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     oledb32: values longer than usual, and what the next call says after them
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#define CONST_VTABLE

#include <stdarg.h>
#include <stdio.h>
#include "windef.h"
#include "winbase.h"
#include "winreg.h"
#include "ole2.h"
#include "msdadc.h"
#include "msdasc.h"
#include "msdaguid.h"
#include "initguid.h"
#include "oledb.h"
#include "oledberr.h"
#include "wine/test.h"

/* A data source with one boolean property */
static HRESULT WINAPI props_QueryInterface(IDBProperties *iface, REFIID riid, void **out);
static HRESULT WINAPI persist_QueryInterface(IPersist *iface, REFIID riid, void **out)
{
    return props_QueryInterface(NULL, riid, out);
}
static ULONG WINAPI persist_AddRef(IPersist *iface) { return 2; }
static ULONG WINAPI persist_Release(IPersist *iface) { return 1; }
static HRESULT WINAPI persist_GetClassID(IPersist *iface, CLSID *clsid)
{
    *clsid = CLSID_OLEDB_CONVERSIONLIBRARY; /* any class with a name */
    return S_OK;
}
static const IPersistVtbl persist_vtbl = { persist_QueryInterface, persist_AddRef, persist_Release, persist_GetClassID };
static IPersist persist = { &persist_vtbl };

static ULONG WINAPI props_AddRef(IDBProperties *iface) { return 2; }
static ULONG WINAPI props_Release(IDBProperties *iface) { return 1; }
static HRESULT WINAPI props_GetProperties(IDBProperties *iface, ULONG idsets, const DBPROPIDSET *ids, ULONG *count, DBPROPSET **sets)
{
    DBPROPSET *set = CoTaskMemAlloc(sizeof(*set));
    DBPROP *prop = CoTaskMemAlloc(sizeof(*prop));

    memset(prop, 0, sizeof(*prop));
    prop->dwPropertyID = DBPROP_AUTH_PERSIST_SENSITIVE_AUTHINFO;
    V_VT(&prop->vValue) = VT_BOOL;
    V_BOOL(&prop->vValue) = VARIANT_FALSE;
    set->rgProperties = prop;
    set->cProperties = 1;
    set->guidPropertySet = DBPROPSET_DBINIT;
    *sets = set;
    *count = 1;
    return S_OK;
}
static HRESULT WINAPI props_GetPropertyInfo(IDBProperties *iface, ULONG idsets, const DBPROPIDSET *ids, ULONG *count,
                                            DBPROPINFOSET **sets, OLECHAR **desc)
{
    static const WCHAR name[] = L"Persist Security Info";
    DBPROPINFOSET *set = CoTaskMemAlloc(sizeof(*set));
    DBPROPINFO *info = CoTaskMemAlloc(sizeof(*info));

    memset(info, 0, sizeof(*info));
    *desc = CoTaskMemAlloc(sizeof(name));
    memcpy(*desc, name, sizeof(name));
    info->pwszDescription = *desc;
    info->dwPropertyID = DBPROP_AUTH_PERSIST_SENSITIVE_AUTHINFO;
    info->vtType = VT_BOOL;
    set->rgPropertyInfos = info;
    set->cPropertyInfos = 1;
    set->guidPropertySet = DBPROPSET_DBINIT;
    *sets = set;
    *count = 1;
    return S_OK;
}
static HRESULT WINAPI props_SetProperties(IDBProperties *iface, ULONG count, DBPROPSET *sets) { return E_NOTIMPL; }
static const IDBPropertiesVtbl props_vtbl =
{
    props_QueryInterface, props_AddRef, props_Release, props_GetProperties, props_GetPropertyInfo, props_SetProperties
};
static IDBProperties props = { &props_vtbl };

static HRESULT WINAPI props_QueryInterface(IDBProperties *iface, REFIID riid, void **out)
{
    if (IsEqualIID(riid, &IID_IPersist)) *out = &persist;
    else if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IDBProperties)) *out = &props;
    else
    {
        *out = NULL;
        return E_NOINTERFACE;
    }
    return S_OK;
}

static HRESULT get_source(IDataInitialize *init, const WCHAR *before, unsigned int len, const WCHAR *after)
{
    WCHAR str[512], *p;
    IUnknown *source = NULL;
    HRESULT hr;

    lstrcpyW(str, before);
    p = str + lstrlenW(str);
    while (len--) *p++ = 'x';
    lstrcpyW(p, after);
    hr = IDataInitialize_GetDataSource(init, NULL, CLSCTX_INPROC_SERVER, str, &IID_IDBInitialize, &source);
    ok(!source == FAILED(hr), "%p, hr %#lx\n", source, hr);
    if (source) IUnknown_Release(source);
    return hr;
}

static void test_mode(void)
{
    static const unsigned int lengths[] = { 5, 63, 64, 65, 300 };
    IDataInitialize *init;
    IUnknown *source;
    HRESULT hr, valid;
    WCHAR *string;
    unsigned int i;

    hr = CoCreateInstance(&CLSID_MSDAINITIALIZE, NULL, CLSCTX_INPROC_SERVER, &IID_IDataInitialize, (void **)&init);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (FAILED(hr)) return;

    /* Without a provider for ODBC a valid string fails too, with another error */
    valid = get_source(init, L"Data Source=dummy;Mode=Read|Share Deny None", 0, L"");
    ok(valid != E_FAIL, "got %#lx\n", valid);

    for (i = 0; i < ARRAY_SIZE(lengths); i++)
    {
        winetest_push_context("%u", lengths[i]);
        hr = get_source(init, L"Data Source=dummy;Mode=", lengths[i], L"");
        ok(hr == E_FAIL, "only: got %#lx\n", hr);
        hr = get_source(init, L"Data Source=dummy;Mode=", lengths[i], L"|Read;");
        ok(hr == E_FAIL, "first: got %#lx\n", hr);
        hr = get_source(init, L"Data Source=dummy;Mode=Read|", lengths[i], L"|Read;");
        ok(hr == E_FAIL, "middle: got %#lx\n", hr);
        hr = get_source(init, L"Data Source=dummy;Mode=Read|", lengths[i], L"");
        ok(hr == E_FAIL, "last: got %#lx\n", hr);

        hr = get_source(init, L"Data Source=dummy;Mode=Read|Share Deny None", 0, L"");
        ok(hr == valid, "next: got %#lx, not %#lx\n", hr, valid);
        source = NULL;
        hr = IDataInitialize_GetDataSource(init, NULL, CLSCTX_INPROC_SERVER, NULL, &IID_IDBInitialize, &source);
        ok(hr == S_OK && source, "next: got %#lx, %p\n", hr, source);
        if (source) IUnknown_Release(source);
        winetest_pop_context();
    }

    /* The buffer of the string holds the text of a boolean */
    string = NULL;
    hr = IDataInitialize_GetInitializationString(init, (IUnknown *)&props, FALSE, &string);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (hr == S_OK)
    {
        IMalloc *alloc;
        SIZE_T size, needed = (lstrlenW(string) + 1) * sizeof(WCHAR);

        ok(!!wcsstr(string, L";Persist Security Info=False"), "got %s\n", wine_dbgstr_w(string));
        CoGetMalloc(1, &alloc);
        size = IMalloc_GetSize(alloc, string);
        ok(size >= needed, "%Iu bytes for %Iu\n", size, needed);
        IMalloc_Release(alloc);
        CoTaskMemFree(string);
    }
    IDataInitialize_Release(init);
}

static void test_convert(void)
{
    static const struct { LONG lbound; DBLENGTH max, copied; DBSTATUS status; } tests[] =
    {
        { 0, 12, 10, DBSTATUS_S_OK }, { 0, 10, 10, DBSTATUS_S_OK }, { 0, 9, 9, DBSTATUS_S_TRUNCATED },
        { 0, 4, 4, DBSTATUS_S_TRUNCATED }, { 0, 0, 0, DBSTATUS_S_TRUNCATED },
        { 5, 12, 10, DBSTATUS_S_OK }, { 5, 4, 4, DBSTATUS_S_TRUNCATED }, { -3, 12, 10, DBSTATUS_S_OK },
    };
    BYTE bytes[16] = "0123456789", out[16];
    IDataConvert *convert;
    DBSTATUS status;
    DBLENGTH len;
    unsigned int i, j;
    HRESULT hr;
    BSTR str;

    hr = CoCreateInstance(&CLSID_OLEDB_CONVERSIONLIBRARY, NULL, CLSCTX_INPROC_SERVER, &IID_IDataConvert, (void **)&convert);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (FAILED(hr)) return;

    for (i = 0; i < ARRAY_SIZE(tests); i++)
    {
        SAFEARRAYBOUND bound = { 10, tests[i].lbound };
        VARIANT v;
        void *data;

        winetest_push_context("array %u", i);
        V_VT(&v) = VT_ARRAY | VT_UI1;
        V_ARRAY(&v) = SafeArrayCreate(VT_UI1, 1, &bound);
        SafeArrayAccessData(V_ARRAY(&v), &data);
        memcpy(data, bytes, 10);
        SafeArrayUnaccessData(V_ARRAY(&v));

        len = 0;
        hr = IDataConvert_GetConversionSize(convert, DBTYPE_VARIANT, DBTYPE_BYTES, NULL, &len, &v);
        ok(hr == S_OK && len == 10, "size: got %#lx, %Iu\n", hr, (SIZE_T)len);

        memset(out, 0xcc, sizeof(out));
        len = 0;
        status = 0xdead;
        hr = IDataConvert_DataConvert(convert, DBTYPE_VARIANT, DBTYPE_BYTES, 0, &len, &v, out, tests[i].max, 0, &status, 0, 0, 0);
        ok(hr == S_OK, "got %#lx\n", hr);
        ok(len == 10, "got %Iu\n", (SIZE_T)len);
        ok(status == tests[i].status, "got %lu\n", status);
        ok(!memcmp(out, bytes, tests[i].copied), "wrong data\n");
        for (j = tests[i].copied; j < sizeof(out); j++)
            if (out[j] != 0xcc) break;
        ok(j == sizeof(out), "byte %u was written\n", j);
        VariantClear(&v);
        winetest_pop_context();
    }

    /* Twice this length is no string length. Nothing is read from the source. */
    str = NULL;
    hr = IDataConvert_DataConvert(convert, DBTYPE_BYTES, DBTYPE_BSTR, (DBLENGTH)0x80000001, &len, bytes, &str, sizeof(str),
                                  0, &status, 0, 0, 0);
    ok(hr == E_OUTOFMEMORY, "got %#lx\n", hr);
    ok(!str, "got %p\n", str);

    hr = IDataConvert_DataConvert(convert, DBTYPE_BYTES, DBTYPE_BSTR, 2, &len, bytes, &str, sizeof(str), 0, &status, 0, 0, 0);
    ok(hr == S_OK, "next: got %#lx\n", hr);
    ok(str && !lstrcmpW(str, L"3031"), "next: got %s\n", wine_dbgstr_w(str));
    SysFreeString(str);

    if (sizeof(void *) == 4)
    {
        static DCINFOTYPE type = DCINFOTYPE_VERSION;
        DCINFO *info;
        IDCInfo *dcinfo;

        hr = IDataConvert_QueryInterface(convert, &IID_IDCInfo, (void **)&dcinfo);
        ok(hr == S_OK, "got %#lx\n", hr);
        info = (DCINFO *)0xdeadbeef;
        hr = IDCInfo_GetInfo(dcinfo, ~0u / sizeof(*info) + 2, &type, &info);
        ok(hr == E_OUTOFMEMORY && !info, "got %#lx, %p\n", hr, info);
        hr = IDCInfo_GetInfo(dcinfo, 1, &type, &info);
        ok(hr == S_OK, "next: got %#lx\n", hr);
        if (hr == S_OK) CoTaskMemFree(info);
        IDCInfo_Release(dcinfo);
    }
    IDataConvert_Release(convert);
}

static BOOL CALLBACK close_dialog(HWND hwnd, LPARAM lparam)
{
    DWORD pid;
    WCHAR name[16];

    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(hwnd) || !GetClassNameW(hwnd, name, ARRAY_SIZE(name)) ||
        lstrcmpW(name, L"#32770"))
        return TRUE;
    PostMessageW(hwnd, WM_COMMAND, IDCANCEL, 0);
    *(BOOL *)lparam = TRUE;
    return FALSE;
}

static DWORD WINAPI close_thread(void *arg)
{
    BOOL *found = arg;
    unsigned int i;

    for (i = 0; i < 100 && !*found; i++)
    {
        Sleep(100);
        EnumWindows(close_dialog, (LPARAM)found);
    }
    return 0;
}

static void test_dialog(void)
{
    WCHAR path[300] = L"Software\\Classes\\CLSID\\", *name;
    IDataSourceLocator *locator;
    IDispatch *connection;
    BOOL found = FALSE;
    HANDLE thread;
    HRESULT hr;
    LSTATUS ret;
    HKEY key;
    unsigned int i;

    /* The longest name a key can have, next to the classes that the page of the providers looks at */
    name = path + lstrlenW(path);
    for (i = 0; i < 255; i++) name[i] = 'x';
    name[i] = 0;
    ret = RegCreateKeyExW(HKEY_CURRENT_USER, path, 0, NULL, 0, KEY_ALL_ACCESS, NULL, &key, NULL);
    ok(!ret, "got %ld\n", ret);
    if (!ret) RegCloseKey(key);

    hr = CoCreateInstance(&CLSID_DataLinks, NULL, CLSCTX_INPROC_SERVER, &IID_IDataSourceLocator, (void **)&locator);
    ok(hr == S_OK, "got %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        thread = CreateThread(NULL, 0, close_thread, &found, 0, NULL);
        connection = (IDispatch *)0xdeadbeef;
        hr = IDataSourceLocator_PromptNew(locator, &connection);
        ok(hr == S_FALSE, "got %#lx\n", hr);
        ok(!connection, "got %p\n", connection);
        WaitForSingleObject(thread, 15000);
        CloseHandle(thread);
        ok(found, "no dialog\n");
        IDataSourceLocator_Release(locator);
    }
    ret = RegDeleteKeyW(HKEY_CURRENT_USER, path);
    ok(!ret, "got %ld\n", ret);
}

START_TEST(limits)
{
    OleInitialize(NULL);
    test_mode();
    test_convert();
    test_dialog();
    OleUninitialize();
}
