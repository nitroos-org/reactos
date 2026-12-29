/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A compound file that ends inside its last stream
 */

#include <apitest.h>

#define COBJMACROS
#include <objbase.h>
#include <ole2.h>

#define OWN_BYTE    0x5a
#define OTHER_BYTE  0xa7
#define NEW_BYTE    0x3c
#define PREFILL     0xee
#define MAX_STREAM  9000
#define MAX_FILE    0x10000

static BYTE file_data[MAX_FILE];

static void make_path(WCHAR *path)
{
    WCHAR dir[MAX_PATH];

    GetTempPathW(ARRAYSIZE(dir), dir);
    GetTempFileNameW(dir, L"stg", 0, path);
}

static BOOL make_docfile(const WCHAR *path, ULONG sector_size, ULONG stream_size, BYTE fill)
{
    STGOPTIONS options = { 1, 0, sector_size };
    BYTE data[MAX_STREAM];
    IStorage *stg = NULL;
    IStream *stm = NULL;
    ULONG written = 0;
    HRESULT hr;

    hr = StgCreateStorageEx(path, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE,
                            STGFMT_DOCFILE, 0, &options, NULL, &IID_IStorage, (void **)&stg);
    ok(hr == S_OK, "create returned %#lx\n", hr);
    if (FAILED(hr))
        return FALSE;

    hr = IStorage_CreateStream(stg, L"data", STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stm);
    ok(hr == S_OK, "create stream returned %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        memset(data, fill, stream_size);
        hr = IStream_Write(stm, data, stream_size, &written);
        ok(hr == S_OK && written == stream_size, "write returned %#lx, %lu bytes\n", hr, written);
        IStream_Release(stm);
    }
    IStorage_Release(stg);
    return written == stream_size;
}

static DWORD load_file(const WCHAR *path)
{
    HANDLE file;
    DWORD size = 0;

    file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "open failed, error %lu\n", GetLastError());
    if (file == INVALID_HANDLE_VALUE)
        return 0;
    ok(ReadFile(file, file_data, sizeof(file_data), &size, NULL), "read failed, error %lu\n", GetLastError());
    CloseHandle(file);
    return size;
}

/* Cuts the file so that the last "missing" bytes of the stream are behind its end. */
static BOOL cut_file(const WCHAR *path, ULONG sector_size, ULONG missing, DWORD *cut)
{
    DWORD size, end;
    HANDLE file;
    BOOL ret;

    size = load_file(path);
    ok(size != 0 && size < sizeof(file_data), "file size %lu\n", size);

    for (end = size; end > 0 && file_data[end - 1] != OWN_BYTE; end--)
        ;

    /* The stream has to be the last thing in the file. */
    if (end == 0 || size - end >= sector_size)
    {
        skip("the stream is not at the end of the file\n");
        return FALSE;
    }
    *cut = end - missing;

    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "open failed, error %lu\n", GetLastError());
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    ret = SetFilePointer(file, *cut, NULL, FILE_BEGIN) == *cut && SetEndOfFile(file);
    ok(ret, "truncation failed, error %lu\n", GetLastError());
    CloseHandle(file);
    return ret;
}

static IStream *open_stream(const WCHAR *path, DWORD mode, IStorage **stg)
{
    IStream *stm = NULL;
    HRESULT hr;

    *stg = NULL;
    hr = StgOpenStorage(path, NULL, mode | STGM_SHARE_EXCLUSIVE, NULL, 0, stg);
    ok(hr == S_OK, "open returned %#lx\n", hr);
    if (FAILED(hr))
        return NULL;
    hr = IStorage_OpenStream(*stg, L"data", NULL, (mode & STGM_READWRITE) | STGM_SHARE_EXCLUSIVE, 0, &stm);
    ok(hr == S_OK, "open stream returned %#lx\n", hr);
    if (FAILED(hr))
    {
        IStorage_Release(*stg);
        *stg = NULL;
        return NULL;
    }
    return stm;
}

static void seek_to(IStream *stm, ULONG position)
{
    LARGE_INTEGER pos;
    HRESULT hr;

    pos.QuadPart = position;
    hr = IStream_Seek(stm, pos, STREAM_SEEK_SET, NULL);
    ok(hr == S_OK, "seek returned %#lx\n", hr);
}

/*
 * Reads "size" bytes at "start"; the file holds the stream up to "present".
 * Windows 10 gives S_OK with the bytes the file has and leaves the rest of the buffer alone.
 */
static void check_read(const WCHAR *path, ULONG start, ULONG size, ULONG present)
{
    BYTE data[MAX_STREAM];
    ULONG i, got = 0, wrong = 0, touched = 0;
    ULONG expected = present > start ? min(size, present - start) : 0;
    IStorage *stg;
    IStream *stm;
    HRESULT hr;

    stm = open_stream(path, STGM_READ, &stg);
    if (!stm)
        return;

    memset(data, PREFILL, sizeof(data));
    seek_to(stm, start);
    hr = IStream_Read(stm, data, size, &got);
    ok(hr == S_OK, "read at %lu returned %#lx\n", start, hr);
    ok(got == expected, "read at %lu gave %lu bytes, expected %lu\n", start, got, expected);

    for (i = 0; i < expected; i++)
        wrong += data[i] != OWN_BYTE;
    for (; i < size; i++)
        touched += data[i] != PREFILL;
    ok(wrong == 0, "read at %lu: %lu bytes of the file are wrong\n", start, wrong);
    ok(touched == 0, "read at %lu: %lu positions behind the end of the file were written\n", start, touched);

    IStream_Release(stm);
    IStorage_Release(stg);
}

static void write_byte(const WCHAR *path, ULONG position)
{
    BYTE value = NEW_BYTE;
    ULONG written = 0;
    IStorage *stg;
    IStream *stm;
    HRESULT hr;

    stm = open_stream(path, STGM_READWRITE, &stg);
    if (!stm)
        return;
    seek_to(stm, position);
    hr = IStream_Write(stm, &value, sizeof(value), &written);
    ok(hr == S_OK && written == 1, "write at %lu returned %#lx, %lu bytes\n", position, hr, written);
    IStream_Release(stm);
    IStorage_Release(stg);
}

/* A write does not complete the sector that the file ends in: the file grows only up to the written byte. */
static void check_write(const WCHAR *path, ULONG sector_size, ULONG stream_size, ULONG present, DWORD cut)
{
    ULONG got = 0, gap = 0, behind = present + 50, i;
    BYTE data[MAX_STREAM];
    IStorage *stg;
    IStream *stm;
    DWORD size;
    HRESULT hr;

    write_byte(path, present - 20);
    size = load_file(path);
    ok(size == cut, "file size %lu after a write before the end at %lu\n", size, cut);

    /* Behind the end: in the sector the file ends in, for a stream that has sectors of its own. */
    if (stream_size < 4096 || behind >= stream_size || present % sector_size == 0 ||
        present / sector_size != behind / sector_size)
        return;

    write_byte(path, behind);
    size = load_file(path);
    ok(size == cut + 51, "file size %lu after a write behind the end at %lu\n", size, cut);

    stm = open_stream(path, STGM_READ, &stg);
    if (!stm)
        return;
    memset(data, PREFILL, sizeof(data));
    hr = IStream_Read(stm, data, stream_size, &got);
    ok(hr == S_OK && got == behind + 1, "read returned %#lx, %lu bytes, expected %lu\n", hr, got, behind + 1);
    if (got == behind + 1)
    {
        for (i = present; i < behind; i++)
            gap += data[i] != 0;
        ok(gap == 0, "%lu positions between the old end and the written byte are not zero\n", gap);
        ok(data[behind] == NEW_BYTE, "the written byte is not there\n");
    }
    IStream_Release(stm);
    IStorage_Release(stg);
}

/* Reads another file in between: the next result must not depend on it. */
static void read_other(const WCHAR *path, ULONG stream_size)
{
    BYTE data[MAX_STREAM];
    IStorage *stg;
    IStream *stm;
    ULONG got;

    stm = open_stream(path, STGM_READ, &stg);
    if (!stm)
        return;
    IStream_Read(stm, data, stream_size, &got);
    IStream_Release(stm);
    IStorage_Release(stg);
}

static void test_cut_file(ULONG sector_size, ULONG stream_size, ULONG missing)
{
    WCHAR path[MAX_PATH], other[MAX_PATH];
    ULONG present = stream_size - missing;
    DWORD cut;

    winetest_push_context("sector %lu, stream %lu, missing %lu", sector_size, stream_size, missing);
    make_path(path);
    make_path(other);

    if (make_docfile(path, sector_size, stream_size, OWN_BYTE) &&
        make_docfile(other, sector_size, stream_size, OTHER_BYTE) &&
        cut_file(path, sector_size, missing, &cut))
    {
        /* The whole stream, its last bytes, then from the end and from behind it. */
        read_other(other, stream_size);
        check_read(path, 0, stream_size, present);
        read_other(other, stream_size);
        check_read(path, present - 10, missing + 10, present);
        check_read(path, present, missing, present);
        if (missing > 50)
            check_read(path, present + 50, missing - 50, present);
        check_write(path, sector_size, stream_size, present, cut);
    }

    DeleteFileW(path);
    DeleteFileW(other);
    winetest_pop_context();
}

/* A transacted write takes the missing end of the stream as zeros. */
static void test_transacted(void)
{
    ULONG got = 0, written = 0, wrong = 0, i;
    BYTE data[MAX_STREAM], value = NEW_BYTE;
    WCHAR path[MAX_PATH];
    IStorage *stg;
    IStream *stm;
    DWORD cut;
    HRESULT hr;

    make_path(path);
    if (make_docfile(path, 512, 6000, OWN_BYTE) && cut_file(path, 512, 100, &cut) &&
        (stm = open_stream(path, STGM_TRANSACTED | STGM_READWRITE, &stg)))
    {
        hr = IStream_Write(stm, &value, sizeof(value), &written);
        ok(hr == S_OK && written == 1, "write returned %#lx, %lu bytes\n", hr, written);
        hr = IStorage_Commit(stg, STGC_DEFAULT);
        ok(hr == S_OK, "commit returned %#lx\n", hr);
        seek_to(stm, 0);
        memset(data, PREFILL, sizeof(data));
        hr = IStream_Read(stm, data, 6000, &got);
        ok(hr == S_OK && got == 6000, "read returned %#lx, %lu bytes\n", hr, got);
        if (got == 6000)
        {
            for (i = 1; i < 6000; i++)
                wrong += data[i] != (i < 5900 ? OWN_BYTE : 0);
            ok(data[0] == NEW_BYTE && wrong == 0, "%lu bytes are wrong\n", wrong);
        }
        IStream_Release(stm);
        IStorage_Release(stg);
    }
    DeleteFileW(path);
}

/* A cut stream that is shorter than 4096 bytes cannot grow beyond that. */
static void test_grow_small(void)
{
    ULARGE_INTEGER size;
    WCHAR path[MAX_PATH];
    IStorage *stg;
    IStream *stm;
    DWORD cut;
    HRESULT hr;

    make_path(path);
    if (make_docfile(path, 512, 1000, OWN_BYTE) && cut_file(path, 512, 30, &cut) &&
        (stm = open_stream(path, STGM_READWRITE, &stg)))
    {
        size.QuadPart = 5000;
        hr = IStream_SetSize(stm, size);
        ok(hr == STG_E_UNKNOWN, "SetSize returned %#lx\n", hr);
        IStream_Release(stm);
        IStorage_Release(stg);
        check_read(path, 0, 5000, 970);
    }
    DeleteFileW(path);
}

/* "data" holds the file's bytes up to "present" and zeros behind them. */
static void check_copied(IStream *stm, ULONG stream_size, ULONG present)
{
    ULONG got = 0, wrong = 0, i;
    BYTE data[MAX_STREAM];
    STATSTG stat;
    HRESULT hr;

    hr = IStream_Stat(stm, &stat, STATFLAG_NONAME);
    ok(hr == S_OK && stat.cbSize.QuadPart == stream_size, "stat returned %#lx, size %lu\n",
       hr, stat.cbSize.LowPart);

    seek_to(stm, 0);
    memset(data, PREFILL, sizeof(data));
    hr = IStream_Read(stm, data, stream_size, &got);
    ok(hr == S_OK && got == stream_size, "read returned %#lx, %lu bytes\n", hr, got);
    if (got != stream_size)
        return;
    for (i = 0; i < stream_size; i++)
        wrong += data[i] != (i < present ? OWN_BYTE : 0);
    ok(wrong == 0, "%lu bytes of the copy are wrong\n", wrong);
}

/* A new compound file; with "freed", one that has free sectors with other bytes in them. */
static IStorage *create_destination(const WCHAR *path, BOOL freed)
{
    BYTE data[MAX_STREAM];
    IStorage *stg = NULL;
    IStream *stm = NULL;
    ULONG written = 0;
    HRESULT hr;

    hr = StgCreateDocfile(path, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &stg);
    ok(hr == S_OK, "create returned %#lx\n", hr);
    if (FAILED(hr) || !freed)
        return stg;

    hr = IStorage_CreateStream(stg, L"old", STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stm);
    ok(hr == S_OK, "create stream returned %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        memset(data, OTHER_BYTE, sizeof(data));
        hr = IStream_Write(stm, data, sizeof(data), &written);
        ok(hr == S_OK, "write returned %#lx\n", hr);
        IStream_Release(stm);
        hr = IStorage_DestroyElement(stg, L"old");
        ok(hr == S_OK, "destroy returned %#lx\n", hr);
    }
    return stg;
}

/*
 * IStorage::CopyTo and IStream::CopyTo take the whole stream, with zeros for the missing part
 * of the last sector. They fail when a whole sector is missing.
 */
static void check_copies(IStorage *src, ULONG stream_size, ULONG present, BOOL whole_sector_missing,
                         BOOL freed)
{
    ULARGE_INTEGER size, read, written;
    IStream *from = NULL, *to = NULL;
    IStorage *dst;
    WCHAR path[MAX_PATH];
    HRESULT hr;

    make_path(path);
    dst = create_destination(path, freed);
    if (!dst)
    {
        DeleteFileW(path);
        return;
    }

    hr = IStorage_CopyTo(src, 0, NULL, NULL, dst);
    if (whole_sector_missing)
    {
        ok(FAILED(hr), "IStorage::CopyTo returned %#lx\n", hr);
    }
    else
    {
        ok(hr == S_OK, "IStorage::CopyTo returned %#lx\n", hr);
        hr = IStorage_OpenStream(dst, L"data", NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &to);
        ok(hr == S_OK, "open stream returned %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            check_copied(to, stream_size, present);
            IStream_Release(to);
        }
    }

    hr = IStorage_OpenStream(src, L"data", NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &from);
    ok(hr == S_OK, "open stream returned %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IStorage_CreateStream(dst, L"second", STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &to);
        ok(hr == S_OK, "create stream returned %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            size.QuadPart = stream_size;
            read.QuadPart = written.QuadPart = 0;
            hr = IStream_CopyTo(from, to, size, &read, &written);
            if (whole_sector_missing)
            {
                ok(FAILED(hr), "IStream::CopyTo returned %#lx\n", hr);
            }
            else
            {
                ok(hr == S_OK, "IStream::CopyTo returned %#lx\n", hr);
                ok(read.QuadPart == stream_size && written.QuadPart == stream_size,
                   "read %lu, written %lu\n", read.LowPart, written.LowPart);
                check_copied(to, stream_size, present);
            }
            IStream_Release(to);
        }
        IStream_Release(from);
    }

    IStorage_Release(dst);
    DeleteFileW(path);
}

static void test_copy(ULONG stream_size, ULONG missing, BOOL whole_sector_missing)
{
    ILockBytes *bytes;
    WCHAR path[MAX_PATH];
    IStorage *stg;
    HGLOBAL memory;
    DWORD cut;
    HRESULT hr;

    winetest_push_context("copy, stream %lu, missing %lu", stream_size, missing);
    make_path(path);
    if (make_docfile(path, 512, stream_size, OWN_BYTE) && cut_file(path, 512, missing, &cut))
    {
        hr = StgOpenStorage(path, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, NULL, 0, &stg);
        ok(hr == S_OK, "open returned %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            check_copies(stg, stream_size, stream_size - missing, whole_sector_missing, FALSE);
            check_copies(stg, stream_size, stream_size - missing, whole_sector_missing, TRUE);
            IStorage_Release(stg);
        }

        /* The same file in memory lock bytes. */
        load_file(path);
        memory = GlobalAlloc(GMEM_MOVEABLE, cut);
        memcpy(GlobalLock(memory), file_data, cut);
        GlobalUnlock(memory);
        hr = CreateILockBytesOnHGlobal(memory, TRUE, &bytes);
        ok(hr == S_OK, "lock bytes returned %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = StgOpenStorageOnILockBytes(bytes, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, NULL, 0, &stg);
            ok(hr == S_OK, "open returned %#lx\n", hr);
            if (SUCCEEDED(hr))
            {
                check_copies(stg, stream_size, stream_size - missing, whole_sector_missing, FALSE);

                /* Sectors that are wholly behind the end give nothing. */
                if (missing > 1500)
                {
                    BYTE data[MAX_STREAM];
                    IStream *stm;
                    ULONG got = 0xdeadbeef;

                    hr = IStorage_OpenStream(stg, L"data", NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &stm);
                    ok(hr == S_OK, "open stream returned %#lx\n", hr);
                    if (SUCCEEDED(hr))
                    {
                        seek_to(stm, 4608);
                        hr = IStream_Read(stm, data, stream_size - 4608, &got);
                        ok(hr == S_OK && got == 0, "read returned %#lx, %lu bytes\n", hr, got);
                        IStream_Release(stm);
                    }
                }
                IStorage_Release(stg);
            }
            ILockBytes_Release(bytes);
        }
    }
    DeleteFileW(path);
    winetest_pop_context();
}

/* A write can still take a cut stream beyond 4096 bytes. */
static void test_grow_by_write(void)
{
    ULONG got = 0, wrong = 0, i;
    BYTE data[MAX_STREAM];
    WCHAR path[MAX_PATH];
    IStorage *stg;
    IStream *stm;
    DWORD cut;
    HRESULT hr;

    make_path(path);
    if (make_docfile(path, 512, 1000, OWN_BYTE) && cut_file(path, 512, 30, &cut))
    {
        write_byte(path, 4999);
        stm = open_stream(path, STGM_READ, &stg);
        if (stm)
        {
            memset(data, PREFILL, sizeof(data));
            hr = IStream_Read(stm, data, 5000, &got);
            ok(hr == S_OK && got == 5000, "read returned %#lx, %lu bytes\n", hr, got);
            if (got == 5000)
            {
                for (i = 0; i < 4999; i++)
                    wrong += data[i] != (i < 970 ? OWN_BYTE : 0);
                ok(wrong == 0 && data[4999] == NEW_BYTE, "%lu bytes are wrong\n", wrong);
            }
            IStream_Release(stm);
            IStorage_Release(stg);
        }
    }
    DeleteFileW(path);
}

/* A property set whose stream is cut near its end is still read. */
static void test_property_set(void)
{
    static const FMTID fmtid = { 0x3f2a6c11, 0x7d40, 0x4b0e, { 0x9a, 0x21, 0x55, 0x1c, 0x6e, 0x02, 0x77, 0x1d } };
    IPropertySetStorage *sets = NULL;
    IPropertyStorage *properties = NULL;
    IStorage *stg = NULL;
    char text[5001];
    PROPSPEC spec;
    PROPVARIANT value;
    WCHAR path[MAX_PATH];
    DWORD cut;
    HRESULT hr;

    make_path(path);
    hr = StgCreateDocfile(path, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &stg);
    ok(hr == S_OK, "create returned %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IStorage_QueryInterface(stg, &IID_IPropertySetStorage, (void **)&sets);
        ok(hr == S_OK, "query returned %#lx\n", hr);
    }
    if (sets)
    {
        hr = IPropertySetStorage_Create(sets, &fmtid, NULL, PROPSETFLAG_ANSI,
                                        STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, &properties);
        ok(hr == S_OK, "create property set returned %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            memset(text, OWN_BYTE, sizeof(text) - 1);
            text[sizeof(text) - 1] = 0;
            spec.ulKind = PRSPEC_PROPID;
            spec.propid = 2;
            value.vt = VT_LPSTR;
            value.pszVal = text;
            hr = IPropertyStorage_WriteMultiple(properties, 1, &spec, &value, 2);
            ok(hr == S_OK, "write returned %#lx\n", hr);
            IPropertyStorage_Release(properties);
        }
        IPropertySetStorage_Release(sets);
    }
    if (stg)
        IStorage_Release(stg);

    if (cut_file(path, 512, 100, &cut))
    {
        hr = StgOpenStorage(path, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, NULL, 0, &stg);
        ok(hr == S_OK, "open returned %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = IStorage_QueryInterface(stg, &IID_IPropertySetStorage, (void **)&sets);
            ok(hr == S_OK, "query returned %#lx\n", hr);
            if (SUCCEEDED(hr))
            {
                hr = IPropertySetStorage_Open(sets, &fmtid, STGM_READ | STGM_SHARE_EXCLUSIVE, &properties);
                ok(hr == S_OK, "open property set returned %#lx\n", hr);
                if (SUCCEEDED(hr))
                {
                    PropVariantInit(&value);
                    hr = IPropertyStorage_ReadMultiple(properties, 1, &spec, &value);
                    ok(hr == S_OK && value.vt == VT_LPSTR, "read returned %#lx, type %u\n", hr, value.vt);
                    PropVariantClear(&value);
                    IPropertyStorage_Release(properties);
                }
                IPropertySetStorage_Release(sets);
            }
            IStorage_Release(stg);
        }
    }
    DeleteFileW(path);
}

/*
 * Writes "data" as the last thing of a new compound file and cuts the file after the
 * first "present" bytes of it.
 */
static BOOL make_cut_stream(const WCHAR *path, const WCHAR *name, const BYTE *content, ULONG size,
                            ULONG present)
{
    DWORD file_size, pos;
    IStorage *stg = NULL;
    IStream *stm = NULL;
    ULONG written = 0;
    HANDLE file;
    BOOL ret;
    HRESULT hr;

    hr = StgCreateDocfile(path, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &stg);
    ok(hr == S_OK, "create returned %#lx\n", hr);
    if (FAILED(hr))
        return FALSE;
    hr = IStorage_CreateStream(stg, name, STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &stm);
    ok(hr == S_OK, "create stream returned %#lx\n", hr);
    if (SUCCEEDED(hr))
    {
        hr = IStream_Write(stm, content, size, &written);
        ok(hr == S_OK && written == size, "write returned %#lx, %lu bytes\n", hr, written);
        IStream_Release(stm);
    }
    IStorage_Release(stg);

    file_size = load_file(path);
    if (written != size || file_size < 512)
        return FALSE;

    /* The stream starts a sector or a 64 byte block of the last sector. */
    pos = file_size > size + 512 ? (file_size - size - 512) & ~63 : 0;
    while (pos + 64 <= file_size && memcmp(file_data + pos, content, min(size, 16)))
        pos += 64;
    if (pos + 64 > file_size)
    {
        skip("the stream is not at the end of the file\n");
        return FALSE;
    }

    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
    ok(file != INVALID_HANDLE_VALUE, "open failed, error %lu\n", GetLastError());
    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    ret = SetFilePointer(file, pos + present, NULL, FILE_BEGIN) == pos + present && SetEndOfFile(file);
    ok(ret, "truncation failed, error %lu\n", GetLastError());
    CloseHandle(file);
    return ret;
}

/* ReadClassStm and OleLoadFromStream take the missing end of the last sector as zeros. */
static void test_class_from_stream(void)
{
    /* A class that nobody registers, whose last six bytes are zeros. */
    static const CLSID clsid = { 0x5a5a5a5a, 0x5a5a, 0x5a5a, { 0x5a, 0x5a, 0, 0, 0, 0, 0, 0 } };
    BYTE content[6000];
    WCHAR path[MAX_PATH];
    IUnknown *object;
    IStorage *stg;
    IStream *stm;
    CLSID read;
    HRESULT hr;

    make_path(path);
    if (make_cut_stream(path, L"data", (const BYTE *)&clsid, sizeof(clsid), 10) &&
        (stm = open_stream(path, STGM_READ, &stg)))
    {
        memset(&read, PREFILL, sizeof(read));
        hr = ReadClassStm(stm, &read);
        ok(hr == S_OK, "ReadClassStm returned %#lx\n", hr);
        ok(IsEqualCLSID(&read, &clsid), "wrong class\n");

        seek_to(stm, 0);
        hr = CoInitialize(NULL);
        ok(hr == S_OK, "CoInitialize returned %#lx\n", hr);
        hr = OleLoadFromStream(stm, &IID_IUnknown, (void **)&object);
        ok(hr == REGDB_E_CLASSNOTREG, "OleLoadFromStream returned %#lx\n", hr);
        CoUninitialize();
        IStream_Release(stm);
        IStorage_Release(stg);
    }

    /* A whole sector is missing. */
    memset(content, OWN_BYTE, sizeof(content));
    if (make_cut_stream(path, L"data", content, sizeof(content), 5120) &&
        (stm = open_stream(path, STGM_READ, &stg)))
    {
        seek_to(stm, 5700);
        hr = ReadClassStm(stm, &read);
        ok(hr == STG_E_READFAULT, "ReadClassStm returned %#lx\n", hr);
        IStream_Release(stm);
        IStorage_Release(stg);
    }
    DeleteFileW(path);
}

static void test_get_convert(ULONG size, ULONG present, HRESULT expected)
{
    static const DWORD magic = 0x02000001;
    BYTE content[6000];
    WCHAR path[MAX_PATH];
    IStorage *stg;
    HRESULT hr;

    memset(content, 0, sizeof(content));
    memcpy(content, &magic, sizeof(magic));
    memset(content + 8, OWN_BYTE, sizeof(content) - 8);

    make_path(path);
    if (make_cut_stream(path, L"\1Ole", content, size, present))
    {
        hr = StgOpenStorage(path, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, NULL, 0, &stg);
        ok(hr == S_OK, "open returned %#lx\n", hr);
        if (SUCCEEDED(hr))
        {
            hr = GetConvertStg(stg);
            ok(hr == expected, "%lu of %lu: GetConvertStg returned %#lx\n", present, size, hr);
            IStorage_Release(stg);
        }
    }
    DeleteFileW(path);
}

static DWORD length_of(const WCHAR *path)
{
    WIN32_FILE_ATTRIBUTE_DATA info;

    return GetFileAttributesExW(path, GetFileExInfoStandard, &info) ? info.nFileSizeLow : 0;
}

/*
 * The length of the file after a write of "count" bytes at "at" into a stream of "size" bytes of which the file
 * holds "present": a stream with sectors of its own makes the file end at the last byte written; small streams
 * make it end with a whole sector once the write passes the end of the file.
 */
static void test_grow_length(ULONG size, ULONG present, ULONG at, ULONG count)
{
    BYTE content[6000];
    WCHAR path[MAX_PATH];
    DWORD cut, expected, end;
    IStorage *stg;
    IStream *stm;
    ULONG written = 0;
    HRESULT hr;

    memset(content, OWN_BYTE, sizeof(content));
    make_path(path);
    if (make_cut_stream(path, L"data", content, size, present))
    {
        cut = length_of(path);
        end = max(present, at + count);
        expected = cut - present + end;
        if (size < 4096 && end > present)
            expected = (expected + 511) & ~511;

        stm = open_stream(path, STGM_READWRITE, &stg);
        if (stm)
        {
            seek_to(stm, at);
            hr = IStream_Write(stm, content, count, &written);
            ok(hr == S_OK && written == count, "write returned %#lx, %lu bytes\n", hr, written);
            IStream_Release(stm);
            IStorage_Release(stg);
            ok(length_of(path) == expected, "%lu of %lu, %lu at %lu: file of %lu bytes, expected %lu\n",
               present, size, count, at, length_of(path), expected);
        }
    }
    DeleteFileW(path);
}

static HRESULT WINAPI object_QueryInterface(IUnknown *iface, REFIID iid, void **object)
{
    if (!IsEqualIID(iid, &IID_IUnknown))
    {
        *object = NULL;
        return E_NOINTERFACE;
    }
    *object = iface;
    return S_OK;
}

static ULONG WINAPI object_AddRef(IUnknown *iface)
{
    return 2;
}

static ULONG WINAPI object_Release(IUnknown *iface)
{
    return 1;
}

static IUnknownVtbl object_vtbl = { object_QueryInterface, object_AddRef, object_Release };
static IUnknown marshaled_object = { &object_vtbl };

/* An object reference of which the stream holds "present" bytes is not used. */
static void test_unmarshal_cut(ULONG present)
{
    BYTE content[256];
    WCHAR path[MAX_PATH];
    LARGE_INTEGER zero;
    ULARGE_INTEGER size;
    IStorage *stg;
    IStream *memory, *stm;
    IUnknown *object;
    HRESULT hr;

    zero.QuadPart = 0;
    size.QuadPart = 0;
    hr = CreateStreamOnHGlobal(NULL, TRUE, &memory);
    ok(hr == S_OK, "CreateStreamOnHGlobal returned %#lx\n", hr);
    hr = CoMarshalInterface(memory, &IID_IUnknown, &marshaled_object, MSHCTX_INPROC, NULL,
                            MSHLFLAGS_TABLESTRONG);
    ok(hr == S_OK, "CoMarshalInterface returned %#lx\n", hr);
    IStream_Seek(memory, zero, STREAM_SEEK_CUR, &size);
    IStream_Seek(memory, zero, STREAM_SEEK_SET, NULL);
    ok(size.QuadPart > present && size.QuadPart <= sizeof(content), "%lu bytes marshaled\n", size.LowPart);
    hr = IStream_Read(memory, content, size.LowPart, NULL);
    ok(hr == S_OK, "read returned %#lx\n", hr);
    IStream_Release(memory);

    make_path(path);
    if (make_cut_stream(path, L"data", content, size.LowPart, present) &&
        (stm = open_stream(path, STGM_READ, &stg)))
    {
        object = &marshaled_object;
        hr = CoUnmarshalInterface(stm, &IID_IUnknown, (void **)&object);
        ok(hr == STG_E_READFAULT, "%lu: CoUnmarshalInterface returned %#lx\n", present, hr);
        ok(object == NULL, "%lu: pointer %p\n", present, object);

        seek_to(stm, 0);
        hr = CoReleaseMarshalData(stm);
        ok(hr == STG_E_READFAULT, "%lu: CoReleaseMarshalData returned %#lx\n", present, hr);

        IStream_Release(stm);
        IStorage_Release(stg);
    }
    DeleteFileW(path);
    CoDisconnectObject(&marshaled_object, 0);
}

static void test_unmarshal_hresult(void)
{
    static const BYTE content[4] = { OWN_BYTE, OWN_BYTE, OWN_BYTE, OWN_BYTE };
    WCHAR path[MAX_PATH];
    IStorage *stg;
    IStream *stm;
    HRESULT value, hr;

    make_path(path);
    if (make_cut_stream(path, L"data", content, sizeof(content), 2) &&
        (stm = open_stream(path, STGM_READ, &stg)))
    {
        memset(&value, PREFILL, sizeof(value));
        hr = CoUnmarshalHresult(stm, &value);
        ok(hr == S_OK, "CoUnmarshalHresult returned %#lx\n", hr);
        ok(value == (OWN_BYTE << 8 | OWN_BYTE), "value %#lx\n", value);
        IStream_Release(stm);
        IStorage_Release(stg);
    }
    DeleteFileW(path);
}

START_TEST(StorageShortFile)
{
    HRESULT hr;

    /* Streams of 4096 bytes and more have their own sectors. */
    test_cut_file(512, 6000, 1);
    test_cut_file(512, 6000, 100);
    test_cut_file(512, 6000, 368); /* on a sector boundary */
    test_cut_file(512, 6000, 600);
    test_cut_file(4096, 6000, 100);
    /* Smaller streams are kept together in one chain. */
    test_cut_file(512, 1000, 30);
    test_cut_file(512, 1000, 40);
    test_cut_file(512, 1000, 100);
    test_transacted();
    test_grow_small();
    test_grow_by_write();
    test_grow_length(6000, 5900, 5890, 200);
    test_grow_length(6000, 5900, 6000, 10);
    test_grow_length(1000, 970, 960, 100);
    test_grow_length(1000, 970, 1000, 10);
    test_grow_length(1000, 900, 890, 1);
    test_grow_length(1000, 900, 950, 1);
    test_copy(6000, 100, FALSE);
    test_copy(6000, 368, TRUE); /* on a sector boundary */
    test_copy(6000, 600, TRUE);
    test_copy(6000, 2000, TRUE);
    test_copy(1000, 30, FALSE);
    test_property_set();
    test_class_from_stream();
    test_get_convert(8, 4, S_FALSE);
    test_get_convert(6000, 0, STG_E_READFAULT);

    hr = CoInitialize(NULL);
    ok(hr == S_OK, "CoInitialize returned %#lx\n", hr);
    test_unmarshal_cut(8);      /* inside the header */
    test_unmarshal_cut(40);     /* inside the standard reference */
    test_unmarshal_hresult();
    CoUninitialize();
}
