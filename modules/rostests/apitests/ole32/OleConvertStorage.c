/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     Test for OleConvertOLESTREAMToIStorage with an object whose data is a compound file, and for
 *              OleConvertIStorageToOLESTREAMEx with a metafile as the presentation
 * COPYRIGHT:   Copyright 2027 Tomas Srnka <tomas.srnka@gmail.com>
 */

#define COBJMACROS
#include <apitest.h>
#include <ole2.h>

#define FORMAT_EMBEDDED 2
#define FORMAT_PRESENTATION 5
#define PICTURE_WIDTH   2540
#define PICTURE_HEIGHT  600

static const CLSID CLSID_Object = { 0x6b1f4ac2, 0x3d5e, 0x4f7b, { 0x9a, 0x11, 0x52, 0xc8, 0x0e, 0x7d, 0x36, 0xa4 } };
static const char ClassName[] = "ReactOS.NoSuchClass";
static const char ClassKey[] = "Software\\Classes\\CLSID\\{6B1F4AC2-3D5E-4F7B-9A11-52C80E7D36A4}";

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
    MEMORY_STREAM *This = CONTAINING_RECORD(pStream, MEMORY_STREAM, Stream);

    if (cb > sizeof(This->Data) - This->Size)
        return 0;
    memcpy(This->Data + This->Size, pv, cb);
    This->Size += cb;
    return cb;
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

static DWORD TakeDword(void)
{
    DWORD Value = 0xdeadbeef;

    StreamGet(&Memory.Stream, &Value, sizeof(Value));
    return Value;
}

static void CheckName(const char *Name)
{
    char Buffer[64] = "";
    DWORD cb = TakeDword();

    ok(cb == strlen(Name) + 1, "%s: length %lu\n", Name, cb);
    StreamGet(&Memory.Stream, Buffer, min(cb, sizeof(Buffer) - 1));
    ok(!strcmp(Buffer, Name), "%s: '%s'\n", Name, Buffer);
}

/* The object as the stream has it: its name, and a compound file */
static void CheckObject(const char *What)
{
    static const BYTE Magic[] = { 0xd0, 0xcf, 0x11, 0xe0, 0xa1, 0xb1, 0x1a, 0xe1 };
    DWORD cb;

    Memory.Position = 0;
    cb = TakeDword();
    ok(cb == 0x501, "%s: version 0x%lx\n", What, cb);
    cb = TakeDword();
    ok(cb == FORMAT_EMBEDDED, "%s: format %lu\n", What, cb);
    CheckName(ClassName);
    cb = TakeDword();
    ok(!cb, "%s: topic %lu\n", What, cb);
    cb = TakeDword();
    ok(!cb, "%s: item %lu\n", What, cb);
    cb = TakeDword();
    ok(cb > sizeof(Contents) && cb <= Memory.Size - Memory.Position, "%s: %lu bytes of data\n", What, cb);
    ok(!memcmp(Memory.Data + Memory.Position, Magic, sizeof(Magic)), "%s: no compound file\n", What);
    Memory.Position += min(cb, Memory.Size - Memory.Position);
    cb = TakeDword();
    ok(cb == 0x501, "%s: version of the presentation 0x%lx\n", What, cb);
}

static void CheckPicture(const char *What, const void *Bits, DWORD cbBits)
{
    DWORD cb;

    CheckObject(What);
    cb = TakeDword();
    ok(cb == FORMAT_PRESENTATION, "%s: format of the presentation %lu\n", What, cb);
    CheckName("METAFILEPICT");
    cb = TakeDword();
    ok(cb == PICTURE_WIDTH, "%s: width %ld\n", What, cb);
    cb = TakeDword();
    ok(cb == (DWORD)-PICTURE_HEIGHT, "%s: height %ld\n", What, cb);
    cb = TakeDword();
    ok(cb == cbBits + 8, "%s: %lu bytes for a metafile of %lu\n", What, cb, cbBits);
    ok(Memory.Size == Memory.Position + 8 + cbBits, "%s: %lu bytes at %lu\n", What, Memory.Size, Memory.Position);
    if (Memory.Size == Memory.Position + 8 + cbBits)
        ok(!memcmp(Memory.Data + Memory.Position + 8, Bits, cbBits), "%s: another metafile\n", What);
}

static void TestPresentation(void)
{
    IStorage *pstg, *pstgBack;
    STGMEDIUM Medium = { 0 };
    LARGE_INTEGER Zero = { { 0 } };
    HMETAFILE hmf;
    HGLOBAL hGlobal;
    CLSID Class;
    BYTE *Bits;
    DWORD cb;
    HDC hdc;
    HKEY hKey, hSub;
    HRESULT hr;

    hdc = CreateMetaFileW(NULL);
    SetMapMode(hdc, MM_ANISOTROPIC);
    SetWindowExtEx(hdc, 100, 100, NULL);
    Rectangle(hdc, 10, 10, 90, 90);
    hmf = CloseMetaFile(hdc);
    cb = GetMetaFileBitsEx(hmf, 0, NULL);
    hGlobal = GlobalAlloc(GMEM_MOVEABLE, cb);
    Bits = HeapAlloc(GetProcessHeap(), 0, cb);
    ok(hmf && cb && hGlobal && Bits, "no metafile\n");
    if (!hmf || !cb || !hGlobal || !Bits)
        return;
    GetMetaFileBitsEx(hmf, cb, Bits);
    memcpy(GlobalLock(hGlobal), Bits, cb);
    GlobalUnlock(hGlobal);
    DeleteMetaFile(hmf);

    /* the name of the class comes from the registry */
    if (RegCreateKeyExA(HKEY_CURRENT_USER, ClassKey, 0, NULL, 0, KEY_WRITE, NULL, &hKey, NULL) != ERROR_SUCCESS)
    {
        skip("no key for the class\n");
        return;
    }
    if (RegCreateKeyExA(hKey, "ProgID", 0, NULL, 0, KEY_WRITE, NULL, &hSub, NULL) == ERROR_SUCCESS)
    {
        RegSetValueExA(hSub, NULL, 0, REG_SZ, (const BYTE *)ClassName, sizeof(ClassName));
        RegCloseKey(hSub);
    }

    hr = StgCreateDocfile(NULL, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE | STGM_DELETEONRELEASE, 0, &pstg);
    ok(hr == S_OK, "StgCreateDocfile 0x%08lx\n", hr);
    hr = WriteClassStg(pstg, &CLSID_Object);
    ok(hr == S_OK, "WriteClassStg 0x%08lx\n", hr);
    hr = WriteFmtUserTypeStg(pstg, RegisterClipboardFormatA(ClassName), (LPOLESTR)L"An object");
    ok(hr == S_OK, "WriteFmtUserTypeStg 0x%08lx\n", hr);
    AddStream(pstg, L"Contents", Contents, sizeof(Contents));

    Medium.tymed = TYMED_HGLOBAL;
    Medium.hGlobal = hGlobal;
    Memory.Size = 0;
    hr = OleConvertIStorageToOLESTREAMEx(pstg, CF_METAFILEPICT, PICTURE_WIDTH, PICTURE_HEIGHT, cb, &Medium, &Memory.Stream);
    ok(hr == S_OK, "global memory: 0x%08lx\n", hr);
    if (hr == S_OK)
    {
        CheckPicture("global memory", Bits, cb);

        /* and back */
        Memory.Position = 0;
        hr = StgCreateDocfile(NULL, STGM_CREATE | STGM_READWRITE | STGM_SHARE_EXCLUSIVE | STGM_DELETEONRELEASE, 0, &pstgBack);
        ok(hr == S_OK, "StgCreateDocfile 0x%08lx\n", hr);
        hr = OleConvertOLESTREAMToIStorage(&Memory.Stream, pstgBack, NULL);
        ok(hr == S_OK, "OleConvertOLESTREAMToIStorage 0x%08lx\n", hr);
        hr = ReadClassStg(pstgBack, &Class);
        ok(hr == S_OK && IsEqualCLSID(&Class, &CLSID_Object), "0x%08lx, class %s\n", hr, wine_dbgstr_guid(&Class));
        CheckStream(pstgBack, L"Contents", Contents, sizeof(Contents));
        IStorage_Release(pstgBack);
    }

    Medium.tymed = TYMED_ISTREAM;
    hr = CreateStreamOnHGlobal(hGlobal, FALSE, &Medium.pstm);
    ok(hr == S_OK, "CreateStreamOnHGlobal 0x%08lx\n", hr);
    IStream_Seek(Medium.pstm, Zero, STREAM_SEEK_SET, NULL);
    Memory.Size = 0;
    hr = OleConvertIStorageToOLESTREAMEx(pstg, CF_METAFILEPICT, PICTURE_WIDTH, PICTURE_HEIGHT, cb, &Medium, &Memory.Stream);
    ok(hr == S_OK, "stream: 0x%08lx\n", hr);
    if (hr == S_OK)
        CheckPicture("stream", Bits, cb);
    ok(IStream_Release(Medium.pstm) == 0, "the stream of the caller has another reference\n");

    /* without a format there is no presentation, and the other arguments are not looked at */
    Memory.Size = 0;
    hr = OleConvertIStorageToOLESTREAMEx(pstg, 0, 0, 0, 0, NULL, &Memory.Stream);
    ok(hr == S_OK, "no format: 0x%08lx\n", hr);
    if (hr == S_OK)
    {
        CheckObject("no format");
        ok(TakeDword() == 0 && Memory.Position == Memory.Size, "no format: %lu bytes at %lu\n", Memory.Size, Memory.Position);
    }

    ok(GlobalFree(hGlobal) == NULL, "the memory of the caller is gone\n");
    HeapFree(GetProcessHeap(), 0, Bits);
    IStorage_Release(pstg);
    RegDeleteKeyA(hKey, "ProgID");
    RegCloseKey(hKey);
    RegDeleteKeyA(HKEY_CURRENT_USER, ClassKey);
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
    TestPresentation();
    OleUninitialize();
}
