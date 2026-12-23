/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Contract rows for range checks on values read from compound files
 */

#include "storagebounds.h"

static void fill_one_stream(IStorage *stg)
{
    sb_add_stream(stg, L"abc", 100, 0x11);
}

/* A file built by our own StgCreateDocfile opens and reads back. */
static void test_valid_file(void)
{
    ILockBytes *lb = sb_make(fill_one_stream);
    IStorage *stg;
    IStream *stm = NULL;
    BYTE buf[128];
    ULONG got = 0;
    HRESULT hr;

    if (!lb)
        return;
    stg = sb_open(lb, STGM_READ, &hr);
    ok_hr(hr, S_OK);
    if (stg)
    {
        hr = IStorage_OpenStream(stg, L"abc", NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stm);
        ok_hr(hr, S_OK);
        if (stm)
        {
            hr = IStream_Read(stm, buf, sizeof(buf), &got);
            ok_hr(hr, S_OK);
            ok(got == 100, "got %lu\n", got);
            ok(buf[0] == 0x11 && buf[99] == 0x11, "data %02x %02x\n", buf[0], buf[99]);
            IStream_Release(stm);
        }
        IStorage_Release(stg);
    }
    ILockBytes_Release(lb);
}

/* Header sector shifts outside the supported set are refused, also when
 * the shifted value would wrap onto a supported size. */
static void test_header_shift(WORD field, WORD value)
{
    ILockBytes *lb = sb_make(fill_one_stream);
    IStorage *stg;
    SIZE_T size;
    BYTE *data;
    HRESULT hr;

    if (!lb)
        return;
    data = sb_lock(lb, &size);
    ok(data != NULL, "no data\n");
    if (data)
    {
        data[field] = (BYTE)value;
        data[field + 1] = (BYTE)(value >> 8);
        sb_unlock(lb);
    }
    stg = sb_open(lb, STGM_READ, &hr);
    ok(FAILED(hr), "field %#x = %u: open returned %#lx\n", field, value, hr);
    ok(stg == NULL, "got a storage\n");
    if (stg)
        IStorage_Release(stg);
    ILockBytes_Release(lb);
}

/* A directory name that fills all 32 characters without a terminator is
 * cut to 31 characters instead of being read past the name field. */
static void test_unterminated_name(void)
{
    ILockBytes *lb = sb_make(fill_one_stream);
    IEnumSTATSTG *en = NULL;
    IStorage *stg;
    STATSTG st;
    SIZE_T size;
    BYTE *data, *de;
    HRESULT hr;
    int i;

    if (!lb)
        return;
    data = sb_lock(lb, &size);
    de = data ? sb_find_entry(data, size, L"abc") : NULL;
    ok(de != NULL, "entry not found\n");
    if (de)
    {
        for (i = 0; i < 32; i++)
        {
            de[i * 2] = 'A';
            de[i * 2 + 1] = 0;
        }
        de[SB_DE_NAMELEN] = 0x40;
        de[SB_DE_NAMELEN + 1] = 0;
    }
    if (data)
        sb_unlock(lb);

    stg = sb_open(lb, STGM_READ, &hr);
    if (stg)
    {
        hr = IStorage_EnumElements(stg, 0, NULL, 0, &en);
        ok_hr(hr, S_OK);
        if (en)
        {
            memset(&st, 0, sizeof(st));
            hr = IEnumSTATSTG_Next(en, 1, &st, NULL);
            ok_hr(hr, S_OK);
            if (hr == S_OK)
            {
                ok(st.pwcsName && wcslen(st.pwcsName) <= 31, "name length %Iu\n",
                   st.pwcsName ? wcslen(st.pwcsName) : 0);
                CoTaskMemFree(st.pwcsName);
            }
            IEnumSTATSTG_Release(en);
        }
        IStorage_Release(stg);
    }
    else
        ok(FAILED(hr), "open returned %#lx\n", hr);
    ILockBytes_Release(lb);
}

/* The HGLOBAL byte array is 32-bit sized: an offset with the high part set
 * is past its end and does not alias the low part. */
static void test_hglobal_offset_high(void)
{
    ILockBytes *lb = NULL;
    ULARGE_INTEGER off;
    BYTE buf[8];
    ULONG got = 0xdead;
    HRESULT hr;

    hr = CreateILockBytesOnHGlobal(NULL, TRUE, &lb);
    ok_hr(hr, S_OK);
    if (!lb)
        return;
    off.QuadPart = 0;
    hr = ILockBytes_WriteAt(lb, off, "hello", 5, NULL);
    ok_hr(hr, S_OK);
    off.u.LowPart = 0;
    off.u.HighPart = 1;
    hr = ILockBytes_ReadAt(lb, off, buf, 5, &got);
    ok(FAILED(hr), "ReadAt at 4 GB returned %#lx, %lu bytes\n", hr, got);
    ILockBytes_Release(lb);
}

/* A property set dictionary entry of length 0 is refused. */
static void fill_named_property(IStorage *stg)
{
    IPropertyStorage *ps = sb_create_propset(stg, PROPSETFLAG_DEFAULT);
    PROPSPEC spec;
    PROPVARIANT var;
    PROPID id = 2;
    LPOLESTR name = (LPOLESTR)L"nm";
    HRESULT hr;

    ok(ps != NULL, "no property storage\n");
    if (!ps)
        return;
    hr = IPropertyStorage_WritePropertyNames(ps, 1, &id, &name);
    ok_hr(hr, S_OK);
    spec.ulKind = PRSPEC_PROPID;
    spec.propid = id;
    PropVariantInit(&var);
    var.vt = VT_I4;
    var.lVal = 7;
    hr = IPropertyStorage_WriteMultiple(ps, 1, &spec, &var, PID_FIRST_USABLE);
    ok_hr(hr, S_OK);
    IPropertyStorage_Commit(ps, STGC_DEFAULT);
    IPropertyStorage_Release(ps);
}

static BOOL patch_dict_len0(BYTE *data, ULONG size)
{
    static const BYTE pat[] = {2, 0, 0, 0, 3, 0, 0, 0, 'n', 0, 'm', 0, 0, 0};
    LONG at = sb_find(data, size, pat, sizeof(pat));

    if (at < 0)
        return FALSE;
    sb_put32(data + at + 4, 0);
    return TRUE;
}

static void test_dictionary_len0(void)
{
    ILockBytes *lb = sb_make(fill_named_property);
    IPropertyStorage *ps = NULL;
    IStorage *stg;
    HRESULT hr;

    if (!lb)
        return;
    stg = sb_open(lb, STGM_READWRITE, &hr);
    ok_hr(hr, S_OK);
    if (stg)
    {
        ok(sb_patch_propset(stg, &sb_fmtid, patch_dict_len0), "dictionary entry not found\n");
        IStorage_Commit(stg, STGC_DEFAULT);
        IStorage_Release(stg);
    }
    stg = sb_open(lb, STGM_READWRITE, &hr);
    ok_hr(hr, S_OK);
    if (stg)
    {
        hr = sb_open_propset(stg, &ps);
        ok(FAILED(hr), "open of the property set returned %#lx\n", hr);
        if (ps)
            IPropertyStorage_Release(ps);
        IStorage_Release(stg);
    }
    ILockBytes_Release(lb);
}

#ifndef DEEP_COUNT
#define DEEP_COUNT 2000
#endif

/* Streams made in name order: each one is the right sibling of the one before, so the tree is as deep as it has entries. */
static void fill_deep(IStorage *stg)
{
    WCHAR name[16];
    IStream *stm;
    UINT i;
    HRESULT hr;

    for (i = 0; i < DEEP_COUNT; i++)
    {
        wsprintfW(name, L"s%05u", i);
        hr = IStorage_CreateStream(stg, name, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stm);
        ok_hr(hr, S_OK);
        if (FAILED(hr))
            return;
        IStream_Release(stm);
    }
}

static void ok_has_last_stream(IStorage *stg, const char *what)
{
    WCHAR name[16];
    IStream *stm = NULL;
    HRESULT hr;

    wsprintfW(name, L"s%05u", DEEP_COUNT - 1);
    hr = IStorage_OpenStream(stg, name, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stm);
    ok(hr == S_OK, "%s: open of the last stream returned %#lx\n", what, hr);
    if (stm)
        IStream_Release(stm);
}

/* A storage that has a chain of DEEP_COUNT entries is valid, and copies, duplicates (a transaction that is
 * opened) and frees (a transaction that is committed) without a limit of depth. */
static void test_deep_storage(void)
{
    ILockBytes *lb = sb_make(fill_deep), *copy_lb = NULL;
    IStorage *stg, *dst = NULL;
    HRESULT hr;

    if (!lb)
        return;

    hr = CreateILockBytesOnHGlobal(NULL, TRUE, &copy_lb);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
    {
        hr = StgCreateDocfileOnILockBytes(copy_lb, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &dst);
        ok_hr(hr, S_OK);
    }
    stg = sb_open(lb, STGM_READ, &hr);
    ok_hr(hr, S_OK);
    if (stg && dst)
    {
        hr = IStorage_CopyTo(stg, 0, NULL, NULL, dst);
        ok_hr(hr, S_OK);
        ok_has_last_stream(dst, "copy");
    }
    if (stg)
        IStorage_Release(stg);
    if (dst)
        IStorage_Release(dst);
    if (copy_lb)
        ILockBytes_Release(copy_lb);

    stg = NULL;
    hr = StgOpenStorageOnILockBytes(lb, NULL, STGM_TRANSACTED | STGM_READWRITE | STGM_SHARE_DENY_NONE, NULL, 0, &stg);
    ok_hr(hr, S_OK);
    if (stg)
    {
        ok_has_last_stream(stg, "transacted open");
        hr = IStorage_Commit(stg, STGC_DEFAULT);
        ok_hr(hr, S_OK);
        ok_has_last_stream(stg, "commit");
        IStorage_Release(stg);
    }
    stg = sb_open(lb, STGM_READ, &hr);
    ok_hr(hr, S_OK);
    if (stg)
    {
        ok_has_last_stream(stg, "reopen");
        IStorage_Release(stg);
    }
    ILockBytes_Release(lb);
}

/* "bb" is the root of the tree of the file and "ccc" its right child: a longer name. */
static void fill_two_elements(IStorage *stg)
{
    IStorage *sub = NULL;
    HRESULT hr;

    sb_add_stream(stg, L"bb", 100, 0x11);
    hr = IStorage_CreateStorage(stg, L"ccc", STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &sub);
    ok_hr(hr, S_OK);
    if (SUCCEEDED(hr))
    {
        sb_add_stream(sub, L"in", 100, 0x22);
        IStorage_Release(sub);
    }
}

/* A damaged file: the tree names "ccc", but the length of the name in its entry is 0. */
static ILockBytes *make_nameless_entry(void)
{
    ILockBytes *lb = sb_make(fill_two_elements);
    SIZE_T size;
    BYTE *data, *de;

    if (!lb)
        return NULL;
    data = sb_lock(lb, &size);
    de = data ? sb_find_entry(data, size, L"ccc") : NULL;
    ok(de != NULL, "entry not found\n");
    if (de)
        de[SB_DE_NAMELEN] = de[SB_DE_NAMELEN + 1] = 0;
    if (data)
        sb_unlock(lb);
    return lb;
}

static void ok_stream(IStorage *stg, const WCHAR *name, BYTE value, const char *what)
{
    IStream *stm = NULL;
    BYTE buf[128];
    ULONG got = 0;
    HRESULT hr;

    hr = IStorage_OpenStream(stg, name, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stm);
    ok(hr == S_OK, "%s: open of %ls returned %#lx\n", what, name, hr);
    if (!stm)
        return;
    hr = IStream_Read(stm, buf, sizeof(buf), &got);
    ok(hr == S_OK && got == 100 && buf[0] == value && buf[99] == value,
       "%s: %ls: hr %#lx, %lu bytes of %02x\n", what, name, hr, got, got ? buf[0] : 0);
    IStream_Release(stm);
}

/* The file still has the directory entry of the storage "ccc" with its content, and the stream "in" in it. */
static void ok_entries_kept(ILockBytes *lb, const char *what)
{
    static const WCHAR ccc[] = L"ccc";
    SIZE_T size, off;
    BYTE *data, *in;
    BOOL found = FALSE;

    data = sb_lock(lb, &size);
    ok(data != NULL, "%s: no data\n", what);
    if (!data)
        return;
    /* The length of the name of "ccc" is 0 in this file, so it is looked for by the characters. */
    for (off = SB_SECTOR; off + 128 <= size && !found; off += 128)
    {
        found = !memcmp(data + off, ccc, sizeof(ccc)) && data[off + SB_DE_TYPE] == STGTY_STORAGE &&
                sb_get32(data + off + SB_DE_CHILD) != 0xFFFFFFFF;
    }
    ok(found, "%s: the entry of ccc was given away\n", what);
    in = sb_find_entry(data, size, L"in");
    ok(in && in[SB_DE_TYPE] == STGTY_STREAM && sb_get32(in + SB_DE_SIZE) == 100,
       "%s: the entry of ccc\\in is gone\n", what);
    sb_unlock(lb);
}

/* What is committed to the file is still there; new_name is the element added to the damaged file, if it was.
 * Windows opens such a file and does not show "ccc", and after a longer name is added it does not find "bb"
 * either, so what becomes of those two is only checked on ReactOS. */
static void ok_nothing_lost(ILockBytes *lb, const WCHAR *new_name, const char *what)
{
    IStorage *stg;
    HRESULT hr;

    stg = sb_open(lb, STGM_READ, &hr);
    ok(hr == S_OK, "%s: reopen returned %#lx\n", what, hr);
    if (!stg)
        return;
    if (is_reactos() || (new_name && wcslen(new_name) < 2))
        ok_stream(stg, L"bb", 0x11, what);
    if (new_name)
        ok_stream(stg, new_name, 0x33, what);
    IStorage_Release(stg);
    if (is_reactos())
        ok_entries_kept(lb, what);
}

/* A new element does not take the entry of one that the tree names, whatever that entry says about its name:
 * not in a direct open, nor when a transaction writes its tree to the file. Whether such a file is refused is
 * left open; nothing that it holds is lost from the file. */
static void test_nameless_entry(DWORD mode, const WCHAR *new_name)
{
    ILockBytes *lb = make_nameless_entry();
    IStorage *stg = NULL;
    IStream *stm = NULL;
    BOOL added = FALSE;
    char what[64];
    BYTE buf[100];
    HRESULT hr;

    if (!lb)
        return;
    sprintf(what, "%s, new stream %ls", (mode & STGM_TRANSACTED) ? "transacted" : "direct", new_name);

    stg = sb_open(lb, mode, &hr);
    if (stg)
    {
        hr = IStorage_CreateStream(stg, new_name, STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stm);
        if (stm)
        {
            memset(buf, 0x33, sizeof(buf));
            added = IStream_Write(stm, buf, sizeof(buf), NULL) == S_OK;
            IStream_Release(stm);
        }
        hr = IStorage_Commit(stg, STGC_DEFAULT);
        if (FAILED(hr))
            added = FALSE;
        IStorage_Release(stg);
    }
    ok_nothing_lost(lb, added ? new_name : NULL, what);
    ILockBytes_Release(lb);
}

START_TEST(StorageBounds)
{
    test_valid_file();
    test_header_shift(SB_HDR_SHIFT, 41);       /* 41 & 31 == 9 */
    test_header_shift(SB_HDR_SHIFT, 8);
    test_header_shift(SB_HDR_MINISHIFT, 38);   /* 38 & 31 == 6 */
    test_unterminated_name();
    test_hglobal_offset_high();
    test_dictionary_len0();
    test_deep_storage();
    /* A name shorter than "ccc" goes to the left of "bb", a longer one to the right of "ccc" */
    test_nameless_entry(STGM_READWRITE, L"a");
    test_nameless_entry(STGM_READWRITE, L"dddd");
    test_nameless_entry(STGM_TRANSACTED | STGM_READWRITE, L"a");
    test_nameless_entry(STGM_TRANSACTED | STGM_READWRITE, L"dddd");
}
