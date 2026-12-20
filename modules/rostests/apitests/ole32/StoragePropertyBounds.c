/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Rows for the read paths of property sets: valid data still reads
 */

#include "storagepropbounds.h"

/* The names of a property set are returned as wide strings whatever the code page of the set. */
static void test_names(DWORD flags, const char *what)
{
    ILockBytes *lb = NULL;
    IStorage *stg = NULL;
    IPropertySetStorage *pss = NULL;
    IPropertyStorage *ps = NULL;
    IEnumSTATPROPSTG *en = NULL;
    STATPROPSTG st;
    PROPSPEC spec;
    PROPVARIANT var;
    PROPID id = 0x10;
    LPOLESTR name = NULL;
    ULONG got = 0;
    HRESULT hr;

    hr = CreateILockBytesOnHGlobal(NULL, TRUE, &lb);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;
    hr = StgCreateDocfileOnILockBytes(lb, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &stg);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
        hr = IStorage_QueryInterface(stg, &IID_IPropertySetStorage, (void **)&pss);
    if (SUCCEEDED(hr))
        hr = IPropertySetStorage_Create(pss, &sb_fmtid, NULL, flags,
                                        STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, &ps);
    ok_hr(hr, S_OK);
    if (ps)
    {
        spec.ulKind = PRSPEC_LPWSTR;
        spec.lpwstr = (LPOLESTR)L"abcdef";
        PropVariantInit(&var);
        var.vt = VT_I4;
        var.lVal = 7;
        hr = IPropertyStorage_WriteMultiple(ps, 1, &spec, &var, id);
        ok_hr(hr, S_OK);

        hr = IPropertyStorage_ReadPropertyNames(ps, 1, &id, &name);
        ok_hr(hr, S_OK);
        ok(name && !lstrcmpW(name, L"abcdef"), "%s: ReadPropertyNames returned %s\n", what, wine_dbgstr_w(name));
        CoTaskMemFree(name);

        hr = IPropertyStorage_Enum(ps, &en);
        ok_hr(hr, S_OK);
        if (en)
        {
            memset(&st, 0, sizeof(st));
            hr = IEnumSTATPROPSTG_Next(en, 1, &st, &got);
            ok_hr(hr, S_OK);
            ok(got == 1 && st.propid == id, "%s: got %lu, id %#lx\n", what, got, st.propid);
            ok(st.lpwstrName && !lstrcmpW(st.lpwstrName, L"abcdef"), "%s: Next returned %s\n", what,
               wine_dbgstr_w(st.lpwstrName));
            CoTaskMemFree(st.lpwstrName);
            IEnumSTATPROPSTG_Release(en);
        }
        IPropertyStorage_Release(ps);
    }
    if (pss)
        IPropertySetStorage_Release(pss);
    if (stg)
        IStorage_Release(stg);
    ILockBytes_Release(lb);
}

/* A property that is serialized in memory, as a property handler gets it. */
static void test_convert(void)
{
    static const BYTE vector_i4[] = {3, 0x10, 0, 0, 3, 0, 0, 0, 1, 0, 0, 0, 2, 0, 0, 0, 3, 0, 0, 0};
    static const BYTE lpwstr[] = {0x1f, 0, 0, 0, 3, 0, 0, 0, 'a', 0, 'b', 0, 0, 0, 0, 0};
    static const BYTE clipdata[] = {0x47, 0, 0, 0, 16, 0, 0, 0, 0xfe, 0xff, 0xff, 0xff, 1, 2, 3, 4};
    struct sp_allocator_vtable vt;
    sp_allocator allocator;
    sp_convert_t convert = sp_get_convert();
    PROPVARIANT pv;
    BOOLEAN ret;

    if (!convert)
    {
        skip("StgConvertPropertyToVariant is not exported\n");
        return;
    }
    sp_init_allocator(&allocator, &vt, FALSE, 0);

    memset(&pv, 0xcc, sizeof(pv));
    ret = convert(vector_i4, CP_WINUNICODE, &pv, &allocator);
    ok(!ret, "returned %d\n", ret);
    ok(pv.vt == (VT_VECTOR | VT_I4), "vt %#x\n", pv.vt);
    if (pv.vt == (VT_VECTOR | VT_I4))
    {
        ok(pv.cal.cElems == 3, "count %lu\n", pv.cal.cElems);
        if (pv.cal.cElems == 3)
            ok(pv.cal.pElems[0] == 1 && pv.cal.pElems[1] == 2 && pv.cal.pElems[2] == 3, "elements %ld %ld %ld\n",
               pv.cal.pElems[0], pv.cal.pElems[1], pv.cal.pElems[2]);
        CoTaskMemFree(pv.cal.pElems);
    }

    memset(&pv, 0xcc, sizeof(pv));
    ret = convert(lpwstr, CP_WINUNICODE, &pv, &allocator);
    ok(!ret, "returned %d\n", ret);
    ok(pv.vt == VT_LPWSTR, "vt %#x\n", pv.vt);
    if (pv.vt == VT_LPWSTR)
    {
        ok(!lstrcmpW(pv.pwszVal, L"ab"), "string %s\n", wine_dbgstr_w(pv.pwszVal));
        CoTaskMemFree(pv.pwszVal);
    }

    memset(&pv, 0xcc, sizeof(pv));
    ret = convert(clipdata, CP_WINUNICODE, &pv, &allocator);
    ok(!ret, "returned %d\n", ret);
    ok(pv.vt == VT_CF, "vt %#x\n", pv.vt);
    if (pv.vt == VT_CF)
    {
        ok(pv.pclipdata && pv.pclipdata->pClipData && pv.pclipdata->ulClipFmt == 0xfffffffe, "clip data %p\n",
           pv.pclipdata);
        if (pv.pclipdata)
        {
            CoTaskMemFree(pv.pclipdata->pClipData);
            CoTaskMemFree(pv.pclipdata);
        }
    }
}

static void test_fmtid_names(void)
{
    WCHAR name[CCH_MAX_PROPSTG_NAME + 1];
    FMTID fmtid;
    HRESULT hr;

    hr = FmtIdToPropStgName(&sb_fmtid, name);
    ok_hr(hr, S_OK);
    memset(&fmtid, 0, sizeof(fmtid));
    hr = PropStgNameToFmtId(name, &fmtid);
    ok_hr(hr, S_OK);
    ok(IsEqualGUID(&fmtid, &sb_fmtid), "fmtid %s\n", wine_dbgstr_guid(&fmtid));
}

/* The code page of an ANSI set comes from the file: one that cannot convert is a failure of the conversion, and not
   a lack of memory. */
static void test_unusable_code_page(void)
{
    ILockBytes *lb = NULL;
    IStorage *stg = NULL;
    IPropertySetStorage *pss = NULL;
    IPropertyStorage *ps = NULL;
    IEnumSTATPROPSTG *en = NULL;
    IStream *stm = NULL;
    STATPROPSTG st;
    PROPSPEC spec;
    PROPVARIANT var;
    IEnumSTATSTG *elements = NULL;
    STATSTG stat;
    PROPID id = 0x10;
    LPOLESTR name = (LPOLESTR)(ULONG_PTR)1;
    ULONG got = 0, i, size = 0;
    BYTE data[2048];
    LARGE_INTEGER zero;
    DWORD cp_marker[2];
    BOOL patched = FALSE;
    HRESULT hr;

    hr = CreateILockBytesOnHGlobal(NULL, TRUE, &lb);
    ok_hr(hr, S_OK);
    if (FAILED(hr))
        return;
    hr = StgCreateDocfileOnILockBytes(lb, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &stg);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
        hr = IStorage_QueryInterface(stg, &IID_IPropertySetStorage, (void **)&pss);
    if (SUCCEEDED(hr))
        hr = IPropertySetStorage_Create(pss, &sb_fmtid, NULL, PROPSETFLAG_ANSI,
                                        STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, &ps);
    ok_hr(hr, S_OK);
    if (ps)
    {
        spec.ulKind = PRSPEC_LPWSTR;
        spec.lpwstr = (LPOLESTR)L"abcdef";
        PropVariantInit(&var);
        var.vt = VT_I4;
        var.lVal = 7;
        hr = IPropertyStorage_WriteMultiple(ps, 1, &spec, &var, id);
        ok_hr(hr, S_OK);
        hr = IPropertyStorage_Commit(ps, STGC_DEFAULT);
        ok_hr(hr, S_OK);
        IPropertyStorage_Release(ps);
        ps = NULL;

        /* Change the code page of the stored set (VT_I2, the one it was written with) to UTF-16BE, which does not
           convert. */
        memset(&stat, 0, sizeof(stat));
        hr = IStorage_EnumElements(stg, 0, NULL, 0, &elements);
        ok_hr(hr, S_OK);
        if (SUCCEEDED(hr))
        {
            hr = IEnumSTATSTG_Next(elements, 1, &stat, NULL);
            IEnumSTATSTG_Release(elements);
        }
        if (hr == S_OK)
        {
            hr = IStorage_OpenStream(stg, stat.pwcsName, NULL, STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &stm);
            CoTaskMemFree(stat.pwcsName);
        }
        if (hr == S_OK)
        {
            zero.QuadPart = 0;
            hr = IStream_Read(stm, data, sizeof(data), &size);
            ok_hr(hr, S_OK);
            cp_marker[0] = VT_I2;
            cp_marker[1] = 0;
            for (i = 0; i + 6 <= size && !patched; i++)
            {
                if (!memcmp(data + i, &cp_marker[0], 4) && *(USHORT *)(data + i + 4) == GetACP())
                {
                    *(USHORT *)(data + i + 4) = 1201;
                    patched = TRUE;
                }
            }
            if (patched)
            {
                IStream_Seek(stm, zero, STREAM_SEEK_SET, NULL);
                hr = IStream_Write(stm, data, size, NULL);
                ok_hr(hr, S_OK);
            }
            IStream_Release(stm);
        }
        if (!patched)
            skip("the code page of the stored set was not found\n");
        else
        {
            hr = IPropertySetStorage_Open(pss, &sb_fmtid, STGM_READWRITE | STGM_SHARE_EXCLUSIVE, &ps);
            if (FAILED(hr))
                skip("the set with that code page is not opened (%#lx)\n", hr);
            else
            {
                hr = IPropertyStorage_ReadPropertyNames(ps, 1, &id, &name);
                ok(hr != STG_E_INSUFFICIENTMEMORY, "ReadPropertyNames returned %#lx\n", hr);
                if (FAILED(hr))
                    ok(name == NULL || name == (LPOLESTR)(ULONG_PTR)1, "name %p\n", name);
                else
                    CoTaskMemFree(name);

                hr = IPropertyStorage_Enum(ps, &en);
                ok_hr(hr, S_OK);
                if (en)
                {
                    memset(&st, 0, sizeof(st));
                    hr = IEnumSTATPROPSTG_Next(en, 1, &st, &got);
                    ok(got == 1, "got %lu\n", got);
                    CoTaskMemFree(st.lpwstrName);
                    IEnumSTATPROPSTG_Release(en);
                }
                IPropertyStorage_Release(ps);
            }
        }
    }
    if (pss)
        IPropertySetStorage_Release(pss);
    if (stg)
        IStorage_Release(stg);
    ILockBytes_Release(lb);
}

START_TEST(StoragePropertyBounds)
{
    CoInitialize(NULL);
    test_names(PROPSETFLAG_ANSI, "ansi");
    test_names(PROPSETFLAG_DEFAULT, "unicode");
    test_convert();
    test_fmtid_names();
    test_unusable_code_page();
    CoUninitialize();
}
