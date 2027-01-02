/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for OleConvertOLESTREAMToIStorage with an object whose data is a compound file
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>

#define FORMAT_EMBEDDED 2

static const CLSID CLSID_Object = { 0x6b1f4ac2, 0x3d5e, 0x4f7b, { 0x9a, 0x11, 0x52, 0xc8, 0x0e, 0x7d, 0x36, 0xa4 } };
static const char ClassName[] = "ReactOS.NoSuchClass";

typedef struct
{
    OLESTREAM Stream;
    BYTE Data[32768];
    DWORD Size, Position;
} MEMORY_STREAM;

static DWORD CALLBACK StreamGet(LPOLESTREAM pStream, void *pv, DWORD cb)
{
    MEMORY_STREAM *This = CONTAINING_RECORD(pStream, MEMORY_STREAM, Stream);

    cb = min(cb, This->Size - This->Position);
    memcpy(pv, This->Data + This->Position, cb);
    This->Position += cb;
    return cb;
}

static DWORD CALLBACK StreamPut(LPOLESTREAM pStream, const void *pv, DWORD cb)
{
    return 0;
}

/* The type of the buffer is not the same in all headers */
static OLESTREAMVTBL StreamVtbl = { (void *)StreamGet, (void *)StreamPut };
static MEMORY_STREAM Memory;
static BYTE Contents[5000], Read[5000];

static void Append(const void *pv, DWORD cb)
{
    memcpy(Memory.Data + Memory.Size, pv, cb);
    Memory.Size += cb;
}

static void AppendDword(DWORD Value)
{
    Append(&Value, sizeof(Value));
}

static void AddStream(IStorage *pstg, const WCHAR *Name, const void *pv, DWORD cb)
{
    IStream *pstm;
    HRESULT hr;

    hr = IStorage_CreateStream(pstg, Name, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, 0, &pstm);
    ok(hr == S_OK, "CreateStream 0x%08lx\n", hr);
    if (hr != S_OK)
        return;
    hr = IStream_Write(pstm, pv, cb, NULL);
    ok(hr == S_OK, "Write 0x%08lx\n", hr);
    IStream_Release(pstm);
}

/* An embedded object in the format of OLE 1: its data is a compound file with a class and two streams, and it has no presentation */
static BOOL MakeObject(void)
{
    ILockBytes *plkb;
    IStorage *pstg;
    HGLOBAL hGlobal;
    STATSTG Stat;
    HRESULT hr;

    hr = CreateILockBytesOnHGlobal(NULL, TRUE, &plkb);
    ok(hr == S_OK, "CreateILockBytesOnHGlobal 0x%08lx\n", hr);
    if (hr != S_OK)
        return FALSE;
    hr = StgCreateDocfileOnILockBytes(plkb, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE, 0, &pstg);
    ok(hr == S_OK, "StgCreateDocfileOnILockBytes 0x%08lx\n", hr);
    if (hr != S_OK)
    {
        ILockBytes_Release(plkb);
        return FALSE;
    }
    hr = WriteClassStg(pstg, &CLSID_Object);
    ok(hr == S_OK, "WriteClassStg 0x%08lx\n", hr);
    AddStream(pstg, L"Contents", Contents, sizeof(Contents));
    AddStream(pstg, L"Small", "small", 5);
    IStorage_Release(pstg);

    hr = ILockBytes_Stat(plkb, &Stat, STATFLAG_NONAME);
    ok(hr == S_OK, "Stat 0x%08lx\n", hr);
    hr = GetHGlobalFromILockBytes(plkb, &hGlobal);
    ok(hr == S_OK, "GetHGlobalFromILockBytes 0x%08lx\n", hr);
    ok(Stat.cbSize.LowPart > sizeof(Contents) && Stat.cbSize.LowPart < sizeof(Memory.Data) - 100, "%lu bytes\n", Stat.cbSize.LowPart);

    Memory.Size = Memory.Position = 0;
    AppendDword(0x501);
    AppendDword(FORMAT_EMBEDDED);
    AppendDword(sizeof(ClassName));
    Append(ClassName, sizeof(ClassName));
    AppendDword(0);
    AppendDword(0);
    AppendDword(Stat.cbSize.LowPart);
    Append(GlobalLock(hGlobal), Stat.cbSize.LowPart);
    GlobalUnlock(hGlobal);
    AppendDword(0x501);
    AppendDword(0);
    ILockBytes_Release(plkb);
    return TRUE;
}

static void CheckStream(IStorage *pstg, const WCHAR *Name, const void *pv, DWORD cb)
{
    IStream *pstm;
    ULONG cbRead = 0;
    HRESULT hr;

    hr = IStorage_OpenStream(pstg, Name, NULL, STGM_READ | STGM_SHARE_EXCLUSIVE, 0, &pstm);
    ok(hr == S_OK, "%ls: OpenStream 0x%08lx\n", Name, hr);
    if (hr != S_OK)
        return;
    hr = IStream_Read(pstm, Read, sizeof(Read), &cbRead);
    ok(SUCCEEDED(hr) && cbRead == cb && !memcmp(Read, pv, cb), "%ls: 0x%08lx, %lu bytes\n", Name, hr, cbRead);
    IStream_Release(pstm);
}

START_TEST(OleConvertStorage)
{
    IStorage *pstg;
    CLSID Class;
    HRESULT hr;
    UINT i;

    for (i = 0; i < sizeof(Contents); i++)
        Contents[i] = (BYTE)(i * 7 + i / 256);
    Memory.Stream.lpstbl = &StreamVtbl;

    hr = OleInitialize(NULL);
    ok(SUCCEEDED(hr), "OleInitialize 0x%08lx\n", hr);
    hr = StgCreateDocfile(NULL, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE | STGM_DELETEONRELEASE, 0, &pstg);
    ok(hr == S_OK, "StgCreateDocfile 0x%08lx\n", hr);
    if (hr == S_OK)
    {
        if (MakeObject())
        {
            hr = OleConvertOLESTREAMToIStorage(&Memory.Stream, pstg, NULL);
            ok(hr == S_OK, "OleConvertOLESTREAMToIStorage 0x%08lx\n", hr);
            ok(Memory.Position == Memory.Size, "%lu of %lu bytes read\n", Memory.Position, Memory.Size);
            hr = ReadClassStg(pstg, &Class);
            ok(hr == S_OK && IsEqualCLSID(&Class, &CLSID_Object), "0x%08lx, class %s\n", hr, wine_dbgstr_guid(&Class));
            CheckStream(pstg, L"Contents", Contents, sizeof(Contents));
            CheckStream(pstg, L"Small", "small", 5);
        }
        IStorage_Release(pstg);
    }
    OleUninitialize();
}
