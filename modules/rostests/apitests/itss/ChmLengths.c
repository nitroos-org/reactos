/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     CHM files with lengths that fit, and ones with lengths that do not
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#define COBJMACROS
#include <windef.h>
#include <winbase.h>
#include <ole2.h>

#define BLOCK 32768
#define NO_VALUE 0xFFFFFFFF

static const CLSID TEST_ITStorage = { 0x5d02926a, 0x212e, 0x11d0, { 0x9d, 0xf9, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xec } };
static const IID TEST_IITStorage = { 0x88cc31de, 0x27ab, 0x11d0, { 0x9d, 0xf9, 0x00, 0xa0, 0xc9, 0x22, 0xe6, 0xec } };

/* The methods up to the one that is used here */
typedef struct IStorageOpener IStorageOpener;
typedef struct
{
    HRESULT (WINAPI *QueryInterface)(IStorageOpener *, REFIID, void **);
    ULONG (WINAPI *AddRef)(IStorageOpener *);
    ULONG (WINAPI *Release)(IStorageOpener *);
    void *CreateDocfile, *CreateDocfileOnILockBytes, *IsStorageFile, *IsStorageILockBytes;
    HRESULT (WINAPI *OpenStorage)(IStorageOpener *, const WCHAR *, IStorage *, DWORD, SNB, DWORD, IStorage **);
} IStorageOpenerVtbl;
struct IStorageOpener { const IStorageOpenerVtbl *lpVtbl; };

static IStorageOpener *s_Opener;
static WCHAR s_FileName[MAX_PATH];

typedef struct
{
    UINT Length, Expanded;
    UCHAR Data[BLOCK + 6144];
} PACKED_BLOCK;

static PUCHAR Put(PUCHAR Out, ULONGLONG Value, UINT Bytes)
{
    while (Bytes--)
    {
        *Out++ = (UCHAR)Value;
        Value >>= 8;
    }
    return Out;
}

static PACKED_BLOCK s_Blocks[2];
static UCHAR s_Plain[2 * BLOCK + 512];

static void FillPlain(void)
{
    UINT i, Value = 1;

    for (i = 0; i < _countof(s_Plain); i++)
    {
        Value = Value * 1103515245 + 12345;
        s_Plain[i] = (UCHAR)(Value >> 16) & 0x3F;
    }
}

/* The text of a match, as a decoder makes it */
static void Match(UINT Position, UINT Length, UINT Offset)
{
    for (; Length--; Position++)
        s_Plain[Position] = s_Plain[Position - Offset];
}

/* LZX: words of 16 bits, from the highest one down */
static PACKED_BLOCK *s_Lzx;
static UINT s_LzxBits;
static BOOL s_Aligned;

static void LzxBits(UINT Value, UINT Count)
{
    while (Count--)
    {
        if (s_LzxBits % 16 == 0)
        {
            Put(s_Lzx->Data + s_Lzx->Length, 0, 2);
            s_Lzx->Length += 2;
        }
        if ((Value >> Count) & 1)
            s_Lzx->Data[s_Lzx->Length - 2 + (s_LzxBits % 16 < 8)] |= 0x80 >> (s_LzxBits % 8);
        s_LzxBits++;
    }
}

/* A complete code: the first Short symbols have Bits - 1 bits, the others Bits */
static void LzxCode(UINT Symbol, UINT Short, UINT Bits)
{
    if (Symbol < Short)
        LzxBits(Symbol, Bits - 1);
    else
        LzxBits(Symbol + Short, Bits);
}

/* The lengths of such a code, as differences to 0. The two of them have one bit each */
static void LzxLengths(UINT First, UINT Last, UINT Short, UINT Bits)
{
    UINT i;

    for (i = 0; i < 20; i++)
        LzxBits(i == 17 - Bits || i == 18 - Bits, 4);
    for (i = First; i < Last; i++)
        LzxBits(i < Short, 1);
}

static void LzxFrame(PACKED_BLOCK *Block, UINT Expanded)
{
    s_Lzx = Block;
    s_LzxBits = 0;
    Block->Length = 0;
    Block->Expanded = Expanded;
}

/* Window of 32 KB: 30 slots for the offset */
static void LzxBlock(UINT Expanded)
{
    UINT i;

    LzxBits(s_Aligned ? 2 : 1, 3);
    LzxBits(Expanded >> 8, 16);
    LzxBits(Expanded, 8);
    for (i = 0; s_Aligned && i < 8; i++)
        LzxBits(3, 3);
    LzxLengths(0, 256, 16, 9);
    LzxLengths(256, 496, 16, 9);
    LzxLengths(0, 249, 7, 8);
}

static void LzxLiterals(const UCHAR *Data, UINT Count)
{
    while (Count--)
        LzxCode(*Data++, 16, 9);
}

/* Offset 0: the last one again */
static void LzxMatch(UINT Length, UINT Offset)
{
    UINT Slot = 0, Extra = 0, Rest = 0, Base;

    if (Offset)
    {
        for (Slot = 3, Base = 3; ; Slot++)
        {
            Extra = Slot < 4 ? 0 : Slot / 2 - 1;
            if (Offset + 2 < Base + (1 << Extra))
                break;
            Base += 1 << Extra;
        }
        Rest = Offset + 2 - Base;
    }
    LzxCode(256 + Slot * 8 + min(Length - 2, 7), 16, 9);
    if (Length >= 9)
        LzxCode(Length - 9, 7, 8);
    if (s_Aligned && Extra >= 3)
    {
        LzxBits(Rest >> 3, Extra - 3);
        LzxBits(Rest & 7, 3);
    }
    else
    {
        LzxBits(Rest, Extra);
    }
}


/* What a file says about itself. The control data is as in a file with a window of 32 KB, reset every two blocks */
typedef struct
{
    UINT PageSize;              /* as the header says it; the pages have PAGE bytes */
    UINT IndexRoot;
    UINT FreeSpace;             /* NO_VALUE: the right one */
    UINT NextPage;
    BOOL IndexPage;             /* the second page is an index that points at itself */
    ULONGLONG ControlLength;
    UINT Control[4];            /* version, reset interval, window size, windows per reset */
    ULONGLONG BlockLength, SecondBlock, PackedLength;
    const char *Extra;          /* one more entry, as it is in the page */
    UINT ExtraLength;
    BOOL NoContents;            /* no entries for the compressed contents: the extra one is the last */
} CHM;

#define PAGE 4096

static CHM Default(void)
{
    CHM Chm = { PAGE, NO_VALUE, NO_VALUE, NO_VALUE, FALSE, 28, { 2, 1, 1, 1 }, BLOCK, NO_VALUE, NO_VALUE, NULL, 0, FALSE };

    return Chm;
}

static PUCHAR PutNumber(PUCHAR Out, ULONGLONG Value)
{
    int Shift;

    for (Shift = 63; Shift > 0; Shift -= 7)
    {
        if (Value >> Shift)
            *Out++ = 0x80 | ((Value >> Shift) & 0x7F);
    }
    *Out++ = Value & 0x7F;
    return Out;
}

static PUCHAR PutEntry(PUCHAR Out, const char *Name, UINT Space, ULONGLONG Start, ULONGLONG Length)
{
    UINT Size = strlen(Name);

    Out = PutNumber(Out, Size);
    memcpy(Out, Name, Size);
    Out = PutNumber(Out + Size, Space);
    Out = PutNumber(Out, Start);
    return PutNumber(Out, Length);
}

static const char s_Text[] = "A file that is not compressed";

/* The compressed contents are s_Blocks */
static void WriteFileOf(const CHM *Chm)
{
    enum { DIRECTORY = 0x78, PAGES = DIRECTORY + 0x54, DATA = PAGES + 2 * PAGE, CONTROL = 64, TABLE = 512, CONTENT = 1024 };
    UINT Packed = s_Blocks[0].Length + s_Blocks[1].Length, Size = DATA + CONTENT + Packed;
    PUCHAR File, Out, Page;
    HANDLE Handle;
    DWORD Written;

    File = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    /* ITSF */
    memcpy(File, "ITSF", 4);
    Out = Put(File + 4, 3, 4);
    Out = Put(Out, 0x60, 4);
    Put(Out, 1, 4);
    Out = Put(File + 0x38, 0x60, 8);
    Out = Put(Out, 0x18, 8);
    Out = Put(Out, DIRECTORY, 8);
    Out = Put(Out, 0x54 + 2 * PAGE, 8);
    Put(Out, DATA, 8);
    /* ITSP */
    Out = File + DIRECTORY;
    memcpy(Out, "ITSP", 4);
    Out = Put(Out + 4, 1, 4);
    Out = Put(Out, 0x54, 4);
    Out = Put(Out, 10, 4);
    Out = Put(Out, Chm->PageSize, 4);
    Out = Put(Out, 2, 4);
    Out = Put(Out, 1, 4);
    Out = Put(Out, Chm->IndexRoot, 4);
    Out = Put(Out, 0, 4);
    Out = Put(Out, 0, 4);
    Out = Put(Out, 2, 4);
    Put(Out, NO_VALUE, 4);
    /* The page of the entries */
    Page = File + PAGES;
    memcpy(Page, "PMGL", 4);
    Put(Page + 12, NO_VALUE, 4);
    Put(Page + 16, Chm->NextPage, 4);
    Out = PutEntry(Page + 20, "/", 0, 0, 0);
    Out = PutEntry(Out, "/packed", 1, 0, 2 * BLOCK);
    Out = PutEntry(Out, "/plain", 0, 0, sizeof(s_Text));
    /* The entries of the format itself come last, and end a listing */
    memcpy(Out, Chm->Extra, Chm->ExtraLength);
    Out += Chm->ExtraLength;
    if (!Chm->NoContents)
    {
        Out = PutEntry(Out, "::DataSpace/Storage/MSCompressed/Content", 0, CONTENT, Packed);
        Out = PutEntry(Out, "::DataSpace/Storage/MSCompressed/ControlData", 0, CONTROL, Chm->ControlLength);
        Out = PutEntry(Out, "::DataSpace/Storage/MSCompressed/Transform/{7FC28940-9D31-11D0-9B27-00A0C91E9C7C}/InstanceData/ResetTable",
                       0, TABLE, 0x28 + 16);
    }
    Put(Page + 4, Chm->FreeSpace != NO_VALUE ? Chm->FreeSpace : PAGE - (Out - Page), 4);
    /* An index page: all names are behind its only entry, which is this page */
    if (Chm->IndexPage)
    {
        Page += PAGE;
        memcpy(Page, "PMGI", 4);
        memcpy(Page + 8, "\1 \1", 3);
        Put(Page + 4, PAGE - 11, 4);
    }
    /* The files */
    Out = File + DATA;
    memcpy(Out, s_Text, sizeof(s_Text));
    memset(Out + CONTROL, 0xCC, TABLE - CONTROL);
    Out = Put(Out + CONTROL, 6, 4);
    memcpy(Out, "LZXC", 4);
    Out = Put(Out + 4, Chm->Control[0], 4);
    Out = Put(Out, Chm->Control[1], 4);
    Out = Put(Out, Chm->Control[2], 4);
    Put(Out, Chm->Control[3], 4);
    Out = File + DATA + TABLE;
    Out = Put(Out, 2, 4);
    Out = Put(Out, 2, 4);
    Out = Put(Out, 8, 4);
    Out = Put(Out, 0x28, 4);
    Out = Put(Out, 2 * BLOCK, 8);
    Out = Put(Out, Chm->PackedLength != NO_VALUE ? Chm->PackedLength : Packed, 8);
    Out = Put(Out, Chm->BlockLength, 8);
    Out = Put(Out, 0, 8);
    Put(Out, Chm->SecondBlock != NO_VALUE ? Chm->SecondBlock : s_Blocks[0].Length, 8);
    Out = File + DATA + CONTENT;
    memcpy(Out, s_Blocks[0].Data, s_Blocks[0].Length);
    memcpy(Out + s_Blocks[0].Length, s_Blocks[1].Data, s_Blocks[1].Length);

    Handle = CreateFileW(s_FileName, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(Handle != INVALID_HANDLE_VALUE, "CreateFileW failed %lu\n", GetLastError());
    ok(WriteFile(Handle, File, Size, &Written, NULL) && Written == Size, "WriteFile failed %lu\n", GetLastError());
    CloseHandle(Handle);
    HeapFree(GetProcessHeap(), 0, File);
}

/* Good: the number of good blocks in the compressed file, or -1 if the storage does not open.
   Entries: the number of entries that are listed, -1: any. Plain: the entry of the plain file is found */
static void Check(int Line, const CHM *Chm, int Good, int Entries, BOOL Plain)
{
    static UCHAR Buffer[BLOCK + 16];
    LARGE_INTEGER Position;
    IEnumSTATSTG *Enum;
    IStorage *Storage;
    IStream *Stream;
    STATSTG Stat;
    HRESULT hr;
    ULONG Size;
    int i;

    WriteFileOf(Chm);
    Storage = NULL;
    hr = s_Opener->lpVtbl->OpenStorage(s_Opener, s_FileName, NULL, STGM_READ | STGM_SHARE_DENY_WRITE, NULL, 0, &Storage);
    ok_(__FILE__, Line)(Good < 0 ? FAILED(hr) : hr == S_OK, "OpenStorage returned 0x%lx\n", hr);
    if (FAILED(hr))
    {
        DeleteFileW(s_FileName);
        return;
    }

    hr = IStorage_EnumElements(Storage, 0, NULL, 0, &Enum);
    ok_(__FILE__, Line)(hr == S_OK, "EnumElements returned 0x%lx\n", hr);
    for (i = 0; hr == S_OK && IEnumSTATSTG_Next(Enum, 1, &Stat, &Size) == S_OK; i++)
        CoTaskMemFree(Stat.pwcsName);
    if (hr == S_OK)
        IEnumSTATSTG_Release(Enum);
    ok_(__FILE__, Line)(Entries < 0 || i == Entries, "%d entries\n", i);

    hr = IStorage_OpenStream(Storage, L"plain", NULL, STGM_READ, 0, &Stream);
    ok_(__FILE__, Line)(Plain ? hr == S_OK : FAILED(hr), "OpenStream returned 0x%lx for the plain file\n", hr);
    if (hr == S_OK)
    {
        Size = 0;
        hr = IStream_Read(Stream, Buffer, sizeof(Buffer), &Size);
        ok_(__FILE__, Line)(hr == S_OK && Size == sizeof(s_Text) && !memcmp(Buffer, s_Text, sizeof(s_Text)),
                            "Read of the plain file returned 0x%lx, %lu bytes\n", hr, Size);
        IStream_Release(Stream);
    }

    hr = IStorage_OpenStream(Storage, L"packed", NULL, STGM_READ, 0, &Stream);
    ok_(__FILE__, Line)(Plain ? hr == S_OK : FAILED(hr), "OpenStream returned 0x%lx for the packed file\n", hr);
    /* From the last block to the first, each twice */
    for (i = 3; hr == S_OK && i >= 0; i--)
    {
        Position.QuadPart = i / 2 * BLOCK;
        hr = IStream_Seek(Stream, Position, STREAM_SEEK_SET, NULL);
        ok_(__FILE__, Line)(hr == S_OK, "Seek returned 0x%lx\n", hr);
        Size = 0;
        memset(Buffer, 0xCC, sizeof(Buffer));
        IStream_Read(Stream, Buffer, BLOCK, &Size);
        if (i / 2 < Good)
        {
            ok_(__FILE__, Line)(Size == BLOCK && !memcmp(Buffer, s_Plain + i / 2 * BLOCK, BLOCK), "block %d: %lu bytes\n", i / 2, Size);
        }
        else
        {
            ok_(__FILE__, Line)(Size == 0 && Buffer[0] == 0xCC, "block %d: %lu bytes\n", i / 2, Size);
        }
        ok_(__FILE__, Line)(Buffer[BLOCK] == 0xCC, "block %d: more than asked for\n", i / 2);
    }
    if (hr == S_OK)
        IStream_Release(Stream);
    IStorage_Release(Storage);
    ok_(__FILE__, Line)(DeleteFileW(s_FileName), "DeleteFileW failed %lu\n", GetLastError());
}

/* Two blocks of the contents. The last match of the second one is TooLong bytes longer than there is room for */
static void MakeBlocks(UINT Length, UINT TooLong)
{
    FillPlain();
    Match(1000, 3, 1);
    Match(1003, 20, 6);
    Match(BLOCK - Length, Length, 1000);
    Match(BLOCK + 100, 200, 30000);
    Match(2 * BLOCK - Length, Length, 5);
    LzxFrame(&s_Blocks[0], BLOCK);
    LzxBits(0, 1);
    LzxBlock(2 * BLOCK);
    LzxLiterals(s_Plain, 1000);
    LzxMatch(3, 1);
    LzxMatch(20, 6);
    LzxLiterals(s_Plain + 1023, BLOCK - Length - 1023);
    LzxMatch(Length, 1000);
    LzxFrame(&s_Blocks[1], BLOCK);
    LzxLiterals(s_Plain + BLOCK, 100);
    LzxMatch(200, 30000);
    LzxLiterals(s_Plain + BLOCK + 300, BLOCK - Length - 300);
    LzxMatch(Length + TooLong, 5);
}

static void TestContents(void)
{
    static const UINT Lengths[] = { 2, 8, 9, 256 };
    CHM Chm = Default();
    UINT i;

    for (i = 0; i < _countof(Lengths) * 4; i++)
    {
        s_Aligned = (i >> 1) & 1;
        winetest_push_context("%s, length %u%s", s_Aligned ? "aligned" : "verbatim", Lengths[i / 4], i & 1 ? " + 1" : "");
        MakeBlocks(Lengths[i / 4], i & 1);
        Check(__LINE__, &Chm, i & 1 ? 1 : 2, 2, TRUE);
        winetest_pop_context();
    }

    /* Stored bytes that come with an offset of 32768 or 32769, then a match that uses it, a block later */
    s_Aligned = FALSE;
    for (i = 0; i < 2; i++)
    {
        FillPlain();
        Match(BLOCK, 10, BLOCK);
        LzxFrame(&s_Blocks[0], BLOCK);
        LzxBits(0, 1);
        LzxBits(3, 3);
        LzxBits(BLOCK >> 8, 16);
        LzxBits(BLOCK, 8);
        Put(Put(Put(s_Blocks[0].Data + 4, BLOCK + i, 4), 1, 4), 1, 4);
        memcpy(s_Blocks[0].Data + 16, s_Plain, BLOCK);
        s_Blocks[0].Length = 16 + BLOCK;
        LzxFrame(&s_Blocks[1], BLOCK);
        LzxBlock(BLOCK);
        LzxMatch(10, 0);
        LzxLiterals(s_Plain + BLOCK + 10, BLOCK - 10);
        Check(__LINE__, &Chm, i ? 1 : 2, 2, TRUE);
    }

    /* The data ends too early */
    MakeBlocks(9, 0);
    s_Blocks[1].Length = 1000;
    Check(__LINE__, &Chm, 1, 2, TRUE);
}

static void TestControl(void)
{
    static const ULONGLONG Lengths[] = { 0, 1, 23, 24, 28, 32, 256, 257, 300, 100000, 0x100000000, 0x100000018, 0x8000000000000000 };
    static const struct { UINT Control[4]; int Good; } Controls[] =
    {
        { { 2, 1, 1, 1 }, 2 },
        { { 1, BLOCK, BLOCK, 1 }, 2 },
        { { 2, 1, 1, 0 }, 0 },
        { { 2, 0, 1, 1 }, 0 },
        { { 2, 1, 0, 1 }, 0 },
        { { 2, 3, 3, 1 }, 0 },          /* not a power of two */
        { { 2, 128, 128, 1 }, 0 },      /* 4 MB */
        { { 1, 16384, 16384, 1 }, 0 },  /* a block does not fit */
        { { 1, 0x80000000, 0x80000000, 1 }, 0 },
        { { 2, 1, 1, 0x80000000 }, 0 }, /* 2 * 0x80000000 */
    };
    static const ULONGLONG BlockLengths[] = { 0, BLOCK + 1, 2 * BLOCK, 0xFFFFFFFF, 0x100000000, 0x8000000000000000 };
    static const ULONGLONG Positions[] = { 1000000, 0x80000000, 0x100000000, 0x8000000000000000, 0xFFFFFFFFFFFFFFF0 };
    CHM Chm;
    UINT i;

    MakeBlocks(9, 0);
    for (i = 0; i < _countof(Lengths); i++)
    {
        winetest_push_context("control data of %I64u bytes", Lengths[i]);
        Chm = Default();
        Chm.ControlLength = Lengths[i];
        Check(__LINE__, &Chm, Lengths[i] < 24 ? 0 : 2, 2, TRUE);
        winetest_pop_context();
    }
    for (i = 0; i < _countof(Controls); i++)
    {
        winetest_push_context("control data %u", i);
        Chm = Default();
        memcpy(Chm.Control, Controls[i].Control, sizeof(Chm.Control));
        Check(__LINE__, &Chm, Controls[i].Good, 2, TRUE);
        winetest_pop_context();
    }
    for (i = 0; i < _countof(BlockLengths); i++)
    {
        winetest_push_context("blocks of %I64u bytes", BlockLengths[i]);
        Chm = Default();
        Chm.BlockLength = BlockLengths[i];
        Check(__LINE__, &Chm, 0, 2, TRUE);
        winetest_pop_context();
    }
    for (i = 0; i < _countof(Positions); i++)
    {
        winetest_push_context("position %I64x", Positions[i]);
        /* The end of the first block and the start of the second */
        Chm = Default();
        Chm.SecondBlock = Positions[i];
        Check(__LINE__, &Chm, 0, 2, TRUE);
        /* The end of the second one */
        Chm = Default();
        Chm.PackedLength = Positions[i];
        Check(__LINE__, &Chm, 1, 2, TRUE);
        winetest_pop_context();
    }
}

static void TestDirectory(void)
{
    static const UINT PageSizes[] = { 0, 1, 19, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFF };
    static const UINT FreeSpaces[] = { PAGE - 19, PAGE, PAGE + 1, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFE };
#define EXTRA(Text) { Text, sizeof(Text) - 1 }
    static const struct { const char *Data; UINT Length; } Extras[] =
    {
        EXTRA("\x7F/x"),                            /* the name is longer than the page */
        EXTRA("\x82\x00/x"),
        EXTRA("\x81\xFF\xFF\xFF\xFF\xFF\xFF\xFF\xFF\x7F/x"),
        EXTRA("\x87\xFF\xFF\xFF\x7F/x"),
        EXTRA("\x02/x"),                            /* nothing behind the name */
        EXTRA("\x02/x\x00\x00"),
        EXTRA("\x02/x\x00\x00\x80"),                /* a number without an end */
        EXTRA("\x80"),
        EXTRA("\x00\x00\x00\x00"),                  /* no name */
        EXTRA("\x01\x00\x00\x00\x00"),
    };
    char Long[2 + 257 + 3];
    CHM Chm;
    UINT i;

    MakeBlocks(9, 0);
    for (i = 0; i < _countof(PageSizes); i++)
    {
        winetest_push_context("pages of %u bytes", PageSizes[i]);
        Chm = Default();
        Chm.PageSize = PageSizes[i];
        Check(__LINE__, &Chm, -1, 0, FALSE);
        winetest_pop_context();
    }
    for (i = 0; i < _countof(FreeSpaces); i++)
    {
        winetest_push_context("%u bytes free", FreeSpaces[i]);
        Chm = Default();
        Chm.FreeSpace = FreeSpaces[i];
        Check(__LINE__, &Chm, 0, 0, FALSE);
        winetest_pop_context();
    }
    /* The entries before it are found */
    for (i = 0; i < _countof(Extras); i++)
    {
        winetest_push_context("entry %u", i);
        Chm = Default();
        Chm.Extra = Extras[i].Data;
        Chm.ExtraLength = Extras[i].Length;
        Chm.NoContents = TRUE;
        Check(__LINE__, &Chm, 0, 2, TRUE);
        winetest_pop_context();
    }

    /* The longest name, and one more */
    for (i = 256; i <= 257; i++)
    {
        memset(Long, 'a', sizeof(Long));
        Long[0] = (char)0x82;
        Long[1] = i - 256;
        Long[2] = '/';
        memset(Long + 2 + i, 0, 3);
        Chm = Default();
        Chm.Extra = Long;
        Chm.ExtraLength = 2 + i + 3;
        Check(__LINE__, &Chm, i == 256 ? 2 : 0, i == 256 ? 3 : 2, TRUE);
    }
    /* The directory itself once more */
    Chm = Default();
    Chm.Extra = "\x01/\x00\x00\x05";
    Chm.ExtraLength = 5;
    Check(__LINE__, &Chm, 2, 3, TRUE);

    /* Pages in a circle */
    Chm = Default();
    Chm.NextPage = 0;
    Chm.NoContents = TRUE;
    Check(__LINE__, &Chm, 0, -1, TRUE);
    Chm = Default();
    Chm.IndexPage = TRUE;
    Chm.IndexRoot = 1;
    Check(__LINE__, &Chm, 0, 2, FALSE);
}

START_TEST(ChmLengths)
{
    WCHAR Path[MAX_PATH];
    HRESULT hr;

    hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    ok(SUCCEEDED(hr), "CoInitializeEx returned 0x%lx\n", hr);
    hr = CoCreateInstance(&TEST_ITStorage, NULL, CLSCTX_INPROC_SERVER, &TEST_IITStorage, (void **)&s_Opener);
    ok(hr == S_OK, "CoCreateInstance returned 0x%lx\n", hr);
    if (hr == S_OK)
    {
        GetTempPathW(_countof(Path), Path);
        GetTempFileNameW(Path, L"chm", 0, s_FileName);
        TestContents();
        TestControl();
        TestDirectory();
        DeleteFileW(s_FileName);
        s_Opener->lpVtbl->Release(s_Opener);
    }
    CoUninitialize();
}
