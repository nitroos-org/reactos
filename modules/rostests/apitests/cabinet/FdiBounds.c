/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     FDICopy: MSZIP, Quantum and LZX blocks that end exactly at the end of the window, and ones that want to go past it; folders with different methods
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>

#include <windef.h>
#include <winbase.h>
#include <stdio.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <fci.h>
#include <fdi.h>

#define BLOCK 32768

/* Files in memory: the cabinet, and what comes out of it */
typedef struct
{
    PUCHAR Data;
    LONG Size, Position;
} MEMORY_FILE;

static MEMORY_FILE s_Cabinet, s_Output;

/* New memory is not empty, and none may be left at the end */
static UINT s_Allocations;

static void * __cdecl MemAlloc(ULONG Size)
{
    void *Memory = HeapAlloc(GetProcessHeap(), 0, Size);

    if (Memory)
    {
        memset(Memory, 0xA5, Size);
        s_Allocations++;
    }
    return Memory;
}

static void __cdecl MemFree(void *Memory)
{
    if (Memory)
        s_Allocations--;
    HeapFree(GetProcessHeap(), 0, Memory);
}

static INT_PTR __cdecl MemOpen(char *Name, int Flags, int Mode)
{
    MEMORY_FILE *File = HeapAlloc(GetProcessHeap(), 0, sizeof(*File));

    *File = s_Cabinet;
    File->Position = 0;
    return (INT_PTR)File;
}

static UINT __cdecl MemRead(INT_PTR Handle, void *Buffer, UINT Size)
{
    MEMORY_FILE *File = (MEMORY_FILE *)Handle;

    Size = min(Size, (UINT)(File->Size - File->Position));
    memcpy(Buffer, File->Data + File->Position, Size);
    File->Position += Size;
    return Size;
}

static UINT __cdecl MemWrite(INT_PTR Handle, void *Buffer, UINT Size)
{
    if (Handle != (INT_PTR)&s_Output || Size > (UINT)(s_Output.Size - s_Output.Position))
        return ~0u;
    memcpy(s_Output.Data + s_Output.Position, Buffer, Size);
    s_Output.Position += Size;
    return Size;
}

static int __cdecl MemClose(INT_PTR Handle)
{
    if (Handle != (INT_PTR)&s_Output)
        HeapFree(GetProcessHeap(), 0, (void *)Handle);
    return 0;
}

static LONG __cdecl MemSeek(INT_PTR Handle, LONG Distance, int From)
{
    MEMORY_FILE *File = (MEMORY_FILE *)Handle;

    File->Position = From == SEEK_SET ? Distance : From == SEEK_CUR ? File->Position + Distance : File->Size + Distance;
    return File->Position;
}

static INT_PTR __cdecl Notify(FDINOTIFICATIONTYPE Type, PFDINOTIFICATION Data)
{
    if (Type == fdintCOPY_FILE)
        return (INT_PTR)&s_Output;
    return Type == fdintCLOSE_FILE_INFO;
}

/* A cabinet with one folder and one file. Checksums are 0, that is, there are none */
typedef struct
{
    UINT Length, Expanded;
    UCHAR Data[BLOCK + 6144];
} PACKED_BLOCK;

static PUCHAR Put(PUCHAR Out, UINT Value, UINT Bytes)
{
    while (Bytes--)
    {
        *Out++ = (UCHAR)Value;
        Value >>= 8;
    }
    return Out;
}

static void Extract(int Line, USHORT Compression, const PACKED_BLOCK *Blocks, UINT Count, const UCHAR *Expected)
{
    UINT i, Total = 0, Size = 36 + 8 + 16 + 2;
    char Name[] = "x.cab", Path[] = "";
    HFDI Fdi;
    ERF Error;
    PUCHAR Out;
    BOOL Ret;

    for (i = 0; i < Count; i++)
    {
        Total += Blocks[i].Expanded;
        Size += 8 + Blocks[i].Length;
    }
    s_Cabinet.Data = Out = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    s_Cabinet.Size = Size;
    /* CFHEADER */
    memcpy(Out, "MSCF", 4);
    Put(Out + 8, Size, 4);
    Put(Out + 16, 44, 4);
    Out[24] = 3;
    Out[25] = 1;
    Put(Out + 26, 1, 2);
    Put(Out + 28, 1, 2);
    /* CFFOLDER */
    Out = Put(Out + 36, 62, 4);
    Out = Put(Out, Count, 2);
    Out = Put(Out, Compression, 2);
    /* CFFILE */
    Out = Put(Out, Total, 4);
    Out = Put(Out, 0, 4 + 2 + 2 + 2);
    Out = Put(Out, 0x20, 2);
    Out = Put(Out, 'f', 2);
    for (i = 0; i < Count; i++)
    {
        Out = Put(Out, 0, 4);
        Out = Put(Out, Blocks[i].Length, 2);
        Out = Put(Out, Blocks[i].Expanded, 2);
        memcpy(Out, Blocks[i].Data, Blocks[i].Length);
        Out += Blocks[i].Length;
    }

    s_Output.Data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Total);
    s_Output.Size = Total;
    s_Output.Position = 0;
    memset(&Error, 0, sizeof(Error));
    s_Allocations = 0;
    Fdi = FDICreate(MemAlloc, MemFree, MemOpen, MemRead, MemWrite, MemClose, MemSeek, cpuUNKNOWN, &Error);
    ok_(__FILE__, Line)(Fdi != NULL, "FDICreate failed\n");
    Ret = FDICopy(Fdi, Name, Path, 0, Notify, NULL, NULL);
    if (Expected)
    {
        ok_(__FILE__, Line)(Ret == TRUE, "FDICopy failed, error %d\n", Error.erfOper);
        ok_(__FILE__, Line)((UINT)s_Output.Position == Total, "%ld bytes, not %u\n", s_Output.Position, Total);
        for (i = 0; i < Total && s_Output.Data[i] == Expected[i]; i++) ;
        ok_(__FILE__, Line)(i == Total, "wrong byte at %u\n", i);
    }
    else
    {
        ok_(__FILE__, Line)(Ret == FALSE, "FDICopy succeeded\n");
        ok_(__FILE__, Line)(Error.erfOper == FDIERROR_CORRUPT_CABINET, "error %d\n", Error.erfOper);
        /* Nothing of the bad block, which is always the last one */
        ok_(__FILE__, Line)((UINT)s_Output.Position == Total - Blocks[Count - 1].Expanded, "%ld bytes\n", s_Output.Position);
    }
    FDIDestroy(Fdi);
    ok_(__FILE__, Line)(s_Allocations == 0, "%d blocks are left\n", (int)s_Allocations);
    HeapFree(GetProcessHeap(), 0, s_Output.Data);
    HeapFree(GetProcessHeap(), 0, s_Cabinet.Data);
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

/* MSZIP: bits from the lowest one up, codes from their highest bit down */
static PACKED_BLOCK *s_Zip;
static UINT s_ZipBits;

static void ZipBits(UINT Value, UINT Count)
{
    for (; Count--; Value >>= 1, s_ZipBits++)
    {
        if (s_ZipBits % 8 == 0)
            s_Zip->Data[s_Zip->Length++] = 0;
        s_Zip->Data[s_Zip->Length - 1] |= (Value & 1) << (s_ZipBits % 8);
    }
}

static void ZipCode(UINT Code, UINT Count)
{
    while (Count--)
        ZipBits(Code >> Count, 1);
}

static void ZipStart(PACKED_BLOCK *Block, UINT Expanded)
{
    s_Zip = Block;
    s_ZipBits = 0;
    Block->Expanded = Expanded;
    Block->Length = 2;
    memcpy(Block->Data, "CK", 2);
}

static void ZipStored(const UCHAR *Data, UINT Length, BOOL Last)
{
    ZipBits(Last, 3);
    s_ZipBits = 0;
    ZipBits(Length, 16);
    ZipBits(~Length, 16);
    while (Length--)
        ZipBits(*Data++, 8);
}

/* A last block with codes of its own: a space (0), length 3 (11), the end (10), and distance 1 (0).
   With all distances the last one of the 32 is 1 */
static void ZipSpaces(BOOL AllDistances)
{
    ZipBits(1, 1);
    ZipBits(2, 2);
    ZipBits(1, 5);                      /* 258 literals and lengths */
    ZipBits(AllDistances ? 31 : 0, 5);  /* 32 distances or one */
    ZipBits(14, 4);
    ZipBits(0, 3 * 2);
    ZipBits(1, 3);                      /* 18, a run of zeros: code 0 */
    ZipBits(0, 3 * 12);
    ZipBits(2, 3);                      /* 2: code 11 */
    ZipBits(0, 3);
    ZipBits(2, 3);                      /* 1: code 10 */
    ZipCode(0, 1);
    ZipBits(32 - 11, 7);
    ZipCode(2, 2);                      /* the space has one bit */
    ZipCode(0, 1);
    ZipBits(138 - 11, 7);
    ZipCode(0, 1);
    ZipBits(85 - 11, 7);
    ZipCode(3, 2);                      /* the end has two */
    ZipCode(3, 2);                      /* length 3 too */
    ZipCode(2, 2);                      /* the first distance has one */
    if (AllDistances)
    {
        ZipCode(0, 1);
        ZipBits(30 - 11, 7);
        ZipCode(2, 2);
    }
}

static void TestZip(void)
{
    UINT i;

    /* A block of stored bytes, then one with the fixed codes: a match of 8 bytes that goes 8 back, and the end */
    for (i = 0; i < 3; i++)
    {
        FillPlain();
        Match(BLOCK - 8, 8, 8);
        ZipStart(&s_Blocks[0], BLOCK);
        ZipStored(s_Plain, BLOCK - 8, FALSE);
        ZipBits(1, 1);
        ZipBits(1, 2);
        ZipCode(6 + (i == 1), 7);       /* length 8, or 9 */
        ZipCode(5, 5);                  /* distance 7 or 8 */
        ZipBits(1, 1);
        if (i == 2)
            ZipCode(0x30, 8);           /* one byte more */
        ZipCode(0, 7);
        Extract(__LINE__, 1, s_Blocks, 1, i ? NULL : s_Plain);
    }

    /* Stored bytes only */
    for (i = 0; i < 2; i++)
    {
        ZipStart(&s_Blocks[0], BLOCK);
        ZipStored(s_Plain, BLOCK, i == 0);
        if (i)
            ZipStored(s_Plain, 1, TRUE);
        Extract(__LINE__, 1, s_Blocks, 1, i ? NULL : s_Plain);
    }

    /* Codes of their own: two literals with one bit, and one distance (no match uses it), or three that cannot be */
    for (i = 0; i < 2; i++)
    {
        static const UCHAR Zeros[2];

        ZipStart(&s_Blocks[0], 2);
        ZipBits(1, 1);
        ZipBits(2, 2);
        ZipBits(0, 5);                  /* 257 literals and lengths */
        ZipBits(i ? 2 : 0, 5);          /* distances */
        ZipBits(14, 4);
        ZipBits(0, 3 * 2);
        ZipBits(1, 3);                  /* 18, a run of zeros: code 1 */
        ZipBits(0, 3 * 14);
        ZipBits(1, 3);                  /* 1: code 0 */
        ZipCode(0, 1);                  /* literal 0 has one bit */
        ZipCode(1, 1);
        ZipBits(138 - 11, 7);
        ZipCode(1, 1);
        ZipBits(117 - 11, 7);
        ZipCode(0, 1);                  /* the end has one bit */
        ZipCode(0, i ? 3 : 1);
        ZipCode(0, 2);
        ZipCode(1, 1);
        Extract(__LINE__, 1, s_Blocks, 1, i ? NULL : Zeros);
    }

    /* Two runs of zeros that are longer than all codes */
    ZipStart(&s_Blocks[0], 2);
    ZipBits(1, 1);
    ZipBits(2, 2);
    ZipBits(0, 5);
    ZipBits(0, 5);
    ZipBits(14, 4);
    ZipBits(0, 3 * 2);
    ZipBits(1, 3);
    ZipBits(0, 3 * 14);
    ZipBits(1, 3);
    for (i = 0; i < 2; i++)
    {
        ZipCode(1, 1);
        ZipBits(138 - 11, 7);
    }
    Extract(__LINE__, 1, s_Blocks, 1, NULL);

    /* A match of three bytes with the only distance code there is, or with the code that has no distance */
    for (i = 0; i < 2; i++)
    {
        ZipStart(&s_Blocks[0], 4);
        ZipSpaces(FALSE);
        ZipCode(0, 1);
        ZipCode(3, 2);
        ZipCode(i, 1);
        ZipCode(2, 2);
        Extract(__LINE__, 1, s_Blocks, 1, i ? NULL : (const UCHAR *)"    ");
    }

    /* The same with all 32 distance codes, of which the first and the last one have a bit. The last two have no distance */
    for (i = 0; i < 2; i++)
    {
        ZipStart(&s_Blocks[0], 4);
        ZipSpaces(TRUE);
        ZipCode(0, 1);
        ZipCode(3, 2);
        ZipCode(i, 1);
        ZipCode(2, 2);
        Extract(__LINE__, 1, s_Blocks, 1, i ? NULL : (const UCHAR *)"    ");
    }

    /* Coded bytes, stored bytes, and empty blocks: whole, and with the data ending too early */
    for (i = 0; i < 2; i++)
    {
        UINT k;

        memset(s_Plain, ' ', 8000);
        ZipStart(&s_Blocks[0], 8000);
        ZipSpaces(FALSE);
        for (k = 0; k < 8000; k++)
            ZipCode(0, 1);
        ZipCode(2, 2);
        s_Blocks[0].Length -= i * 500;
        Extract(__LINE__, 1, s_Blocks, 1, i ? NULL : s_Plain);

        FillPlain();
        ZipStart(&s_Blocks[0], 4000);
        ZipStored(s_Plain, 4000, TRUE);
        s_Blocks[0].Length -= i * 100;
        Extract(__LINE__, 1, s_Blocks, 1, i ? NULL : s_Plain);

        ZipStart(&s_Blocks[0], 100);
        for (k = 0; k < 1000; k++)
            ZipStored(NULL, 0, FALSE);
        if (!i)
            ZipStored(s_Plain, 100, TRUE);
        Extract(__LINE__, 1, s_Blocks, 1, i ? NULL : s_Plain);
    }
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

static void TestLzx(void)
{
    static const UINT Lengths[] = { 2, 8, 9, 257 };
    const USHORT Compression = 3 | (15 << 8);
    UINT i, Length;

    for (i = 0; i < _countof(Lengths) * 4; i++)
    {
        BOOL TooLong = i & 1;

        s_Aligned = (i >> 1) & 1;
        Length = Lengths[i / 4];
        if (Length + TooLong > 257)
            continue;
        winetest_push_context("LZX %s, length %u%s", s_Aligned ? "aligned" : "verbatim", Length, TooLong ? " + 1" : "");

        /* One block in two frames. The second one starts with a match that goes around the window */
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
        Extract(__LINE__, Compression, s_Blocks, 2, TooLong ? NULL : s_Plain);
        winetest_pop_context();
    }

    /* Stored bytes that come with an offset of 32768 or 32769, then a match that uses it, a frame later */
    for (i = 0; i < 2; i++)
    {
        s_Aligned = FALSE;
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
        LzxFrame(&s_Blocks[1], 110);
        LzxBlock(110);
        LzxMatch(10, 0);
        LzxLiterals(s_Plain + BLOCK + 10, 100);
        Extract(__LINE__, Compression, s_Blocks, 2, i ? NULL : s_Plain);
    }

    /* A frame that goes around the window, in two blocks of which each one fits */
    FillPlain();
    LzxFrame(&s_Blocks[0], 20000);
    LzxBits(0, 1);
    LzxBlock(BLOCK);
    LzxLiterals(s_Plain, 20000);
    LzxFrame(&s_Blocks[1], BLOCK);
    LzxLiterals(s_Plain, BLOCK - 20000);
    LzxBits(1, 3);
    LzxBits(20000 >> 8, 16);
    LzxBits(20000, 8);
    /* The same lengths again: no difference */
    for (i = 0; i < 3; i++)
    {
        UINT k;

        for (k = 0; k < 20; k++)
            LzxBits(k < 2, 4);
        for (k = 0; k < (i == 0 ? 256 : i == 1 ? 240 : 249); k++)
            LzxBits(0, 1);
    }
    LzxLiterals(s_Plain, 20000);
    Extract(__LINE__, Compression, s_Blocks, 2, NULL);

    /* The data ends in the middle of the literals */
    for (i = 0; i < 4; i++)
    {
        s_Aligned = i >> 1;
        LzxFrame(&s_Blocks[0], 20000);
        LzxBits(0, 1);
        LzxBlock(20000);
        LzxLiterals(s_Plain, 20000);
        s_Blocks[0].Length -= (i & 1) * 10000;
        Extract(__LINE__, Compression, s_Blocks, 1, i & 1 ? NULL : s_Plain);
    }
    s_Aligned = FALSE;

    /* More than a frame may have */
    LzxFrame(&s_Blocks[0], BLOCK + 1);
    LzxBits(0, 1);
    LzxBlock(BLOCK + 1);
    LzxLiterals(s_Plain, BLOCK + 1);
    Extract(__LINE__, 3 | (16 << 8), s_Blocks, 1, NULL);
}

/* Quantum: symbols by an arithmetic code with models that adapt, and plain bits between them */
typedef struct { USHORT Symbol, Frequency; } ITEM;

typedef struct
{
    UINT Entries, Shifts;
    ITEM Items[65];
} MODEL;

static MODEL s_Selector, s_Position4, s_Position5, s_Position6, s_Length6;
static MODEL s_Literals[4];
static UCHAR s_Coded[8 * 4096];                         /* one byte for each bit of the code */
static struct { UINT At, Value, Count; } s_Raw[64];     /* the plain bits, and how many bits of the code are before them */
static UINT s_CodedCount, s_RawCount, s_ShiftCount, s_Pending;
static USHORT s_High, s_Low;

static void ModelInit(MODEL *Model, UINT Entries, UINT First)
{
    UINT i;

    Model->Entries = Entries;
    Model->Shifts = 4;
    for (i = 0; i <= Entries; i++)
    {
        Model->Items[i].Symbol = First + i;
        Model->Items[i].Frequency = Entries - i;
    }
}

static void CodedBit(UINT Bit)
{
    s_Coded[s_CodedCount++] = Bit;
    for (; s_Pending; s_Pending--)
        s_Coded[s_CodedCount++] = !Bit;
}

static void Symbol(MODEL *Model, UINT Value)
{
    UINT i, k, Range = s_High - s_Low + 1, Total = Model->Items[0].Frequency;

    for (i = 1; Model->Items[i - 1].Symbol != Value; i++) ;
    s_High = s_Low + Model->Items[i - 1].Frequency * Range / Total - 1;
    s_Low = s_Low + Model->Items[i].Frequency * Range / Total;
    for (;;)
    {
        if ((s_Low & 0x8000) == (s_High & 0x8000))
        {
            CodedBit(s_Low >> 15);
        }
        else if ((s_Low & 0x4000) && !(s_High & 0x4000))
        {
            s_Pending++;
            s_Low &= 0x3FFF;
            s_High |= 0x4000;
        }
        else
        {
            break;
        }
        s_Low <<= 1;
        s_High = (s_High << 1) | 1;
        s_ShiftCount++;
    }

    for (k = 0; k < i; k++)
        Model->Items[k].Frequency += 8;
    if (Model->Items[0].Frequency <= 3800)
        return;
    if (--Model->Shifts)
    {
        for (k = Model->Entries; k--;)
        {
            Model->Items[k].Frequency >>= 1;
            if (Model->Items[k].Frequency <= Model->Items[k + 1].Frequency)
                Model->Items[k].Frequency = Model->Items[k + 1].Frequency + 1;
        }
        return;
    }

    /* Now and then the symbols are sorted: from sums to frequencies, half of them, and back */
    Model->Shifts = 50;
    for (k = 0; k < Model->Entries; k++)
        Model->Items[k].Frequency = (Model->Items[k].Frequency - Model->Items[k + 1].Frequency + 1) >> 1;
    for (k = 0; k + 1 < Model->Entries; k++)
    {
        for (i = k + 1; i < Model->Entries; i++)
        {
            if (Model->Items[k].Frequency < Model->Items[i].Frequency)
            {
                ITEM Item = Model->Items[k];

                Model->Items[k] = Model->Items[i];
                Model->Items[i] = Item;
            }
        }
    }
    for (k = Model->Entries; k--;)
        Model->Items[k].Frequency += Model->Items[k + 1].Frequency;
}

static void RawBits(UINT Value, UINT Count)
{
    /* The decoder is 16 bits ahead */
    s_Raw[s_RawCount].At = 16 + s_ShiftCount;
    s_Raw[s_RawCount].Value = Value;
    s_Raw[s_RawCount++].Count = Count;
}

/* Window of 1 KB */
static void QuantumStart(void)
{
    UINT i;

    ModelInit(&s_Selector, 7, 0);
    ModelInit(&s_Position4, 20, 0);
    ModelInit(&s_Position5, 20, 0);
    ModelInit(&s_Position6, 20, 0);
    ModelInit(&s_Length6, 27, 0);
    for (i = 0; i < 4; i++)
        ModelInit(&s_Literals[i], 64, i * 64);
}

static void QuantumFrame(void)
{
    s_CodedCount = s_RawCount = s_ShiftCount = s_Pending = 0;
    s_High = 0xFFFF;
    s_Low = 0;
}

static void QuantumLiterals(const UCHAR *Data, UINT Count)
{
    for (; Count--; Data++)
    {
        Symbol(&s_Selector, *Data / 64);
        Symbol(&s_Literals[*Data / 64], *Data);
    }
}

/* 5 and more bytes */
static void QuantumMatch(UINT Length, UINT Offset)
{
    MODEL *Model = Length == 3 ? &s_Position4 : Length == 4 ? &s_Position5 : &s_Position6;
    UINT Slot, Extra, Base;

    Symbol(&s_Selector, min(Length, 5) + 1);
    if (Length >= 5)
    {
        for (Slot = 0, Base = 0; ; Slot++)
        {
            Extra = Slot < 2 ? 0 : (Slot - 2) / 4;
            if (Length - 5 < Base + (1 << Extra))
                break;
            Base += 1 << Extra;
        }
        Symbol(&s_Length6, Slot);
        if (Extra)
            RawBits(Length - 5 - Base, Extra);
    }
    for (Slot = 0, Base = 0; ; Slot++)
    {
        Extra = Slot < 2 ? 0 : (Slot - 2) / 2;
        if (Offset - 1 < Base + (1 << Extra))
            break;
        Base += 1 << Extra;
    }
    Symbol(Model, Slot);
    if (Extra)
        RawBits(Offset - 1 - Base, Extra);
}

static void QuantumEnd(PACKED_BLOCK *Block, UINT Expanded)
{
    UINT i, Raw = 0, Bits = 0, k;

    s_Pending++;
    CodedBit((s_Low >> 14) & 1);
    while (s_CodedCount < s_ShiftCount + 48)
        s_Coded[s_CodedCount++] = 0;
    memset(Block->Data, 0, sizeof(Block->Data));
    for (i = 0; i < s_CodedCount; i++)
    {
        for (; Raw < s_RawCount && s_Raw[Raw].At == i; Raw++)
        {
            for (k = s_Raw[Raw].Count; k--; Bits++)
                Block->Data[Bits / 8] |= ((s_Raw[Raw].Value >> k) & 1) << (7 - Bits % 8);
        }
        Block->Data[Bits / 8] |= s_Coded[i] << (7 - Bits % 8);
        Bits++;
    }
    Block->Length = (Bits + 7) / 8;
    Block->Expanded = Expanded;
}

static void TestQuantum(void)
{
    static const UINT Lengths[] = { 3, 4, 5, 30, 200 };
    const USHORT Compression = 2 | (1 << 4) | (10 << 8);
    UINT i, Length;

    for (i = 0; i < _countof(Lengths) * 2; i++)
    {
        Length = Lengths[i / 2];
        winetest_push_context("Quantum, length %u%s", Length, i & 1 ? " + 1" : "");
        /* Two frames of the window's size. The second one starts with a match that goes around it */
        FillPlain();
        s_Plain[5] = 0xF0;
        Match(400, 40, 7);
        Match(1024 - Length, Length, 300);
        Match(1024 + 10, 100, 900);
        Match(2048 - Length, Length, 2);
        QuantumStart();
        QuantumFrame();
        QuantumLiterals(s_Plain, 400);
        QuantumMatch(40, 7);
        QuantumLiterals(s_Plain + 440, 1024 - 440 - Length);
        QuantumMatch(Length, 300);
        QuantumEnd(&s_Blocks[0], 1024);
        QuantumFrame();
        QuantumLiterals(s_Plain + 1024, 10);
        QuantumMatch(100, 900);
        QuantumLiterals(s_Plain + 1024 + 110, 1024 - 110 - Length);
        QuantumMatch(Length + (i & 1), 2);
        QuantumEnd(&s_Blocks[1], 1024);
        Extract(__LINE__, Compression, s_Blocks, 2, i & 1 ? NULL : s_Plain);
        winetest_pop_context();
    }

    /* The data ends in the middle of the literals */
    for (i = 0; i < 2; i++)
    {
        FillPlain();
        QuantumStart();
        QuantumFrame();
        QuantumLiterals(s_Plain, 1024);
        QuantumEnd(&s_Blocks[0], 1024);
        s_Blocks[0].Length -= i * 400;
        Extract(__LINE__, Compression, s_Blocks, 1, i ? NULL : s_Plain);
    }

    /* More than a frame may have, in a window that is large enough */
    s_Blocks[0].Expanded = BLOCK + 1;
    Extract(__LINE__, 2 | (1 << 4) | (16 << 8), s_Blocks, 1, NULL);
}

/* A cabinet with a file in each of three folders. The last one may have a window size that cannot be */
static void ExtractFolders(int Line, const USHORT *Compression, PACKED_BLOCK *const *Blocks, const UCHAR *Expected, BOOL Good)
{
    UINT i, Total = 0, Size = 36 + 3 * (8 + 16 + 2), Start = Size;
    char Name[] = "x.cab", Path[] = "";
    HFDI Fdi;
    ERF Error;
    PUCHAR Out;
    BOOL Ret;

    for (i = 0; i < 3; i++)
    {
        Total += Blocks[i]->Expanded;
        Size += 8 + Blocks[i]->Length;
    }
    s_Cabinet.Data = Out = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Size);
    s_Cabinet.Size = Size;
    memcpy(Out, "MSCF", 4);
    Put(Out + 8, Size, 4);
    Put(Out + 16, 36 + 3 * 8, 4);
    Out[24] = 3;
    Out[25] = 1;
    Put(Out + 26, 3, 2);
    Put(Out + 28, 3, 2);
    Out += 36;
    for (i = 0; i < 3; i++)
    {
        Out = Put(Out, Start, 4);
        Out = Put(Out, 1, 2);
        Out = Put(Out, Compression[i], 2);
        Start += 8 + Blocks[i]->Length;
    }
    for (i = 0; i < 3; i++)
    {
        Out = Put(Out, Blocks[i]->Expanded, 4);
        Out = Put(Out, 0, 4);
        Out = Put(Out, i, 2);
        Out = Put(Out, 0, 2 + 2);
        Out = Put(Out, 0x20, 2);
        Out = Put(Out, 'f', 2);
    }
    for (i = 0; i < 3; i++)
    {
        Out = Put(Out, 0, 4);
        Out = Put(Out, Blocks[i]->Length, 2);
        Out = Put(Out, Blocks[i]->Expanded, 2);
        memcpy(Out, Blocks[i]->Data, Blocks[i]->Length);
        Out += Blocks[i]->Length;
    }

    s_Output.Data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Total);
    s_Output.Size = Total;
    s_Output.Position = 0;
    memset(&Error, 0, sizeof(Error));
    s_Allocations = 0;
    Fdi = FDICreate(MemAlloc, MemFree, MemOpen, MemRead, MemWrite, MemClose, MemSeek, cpuUNKNOWN, &Error);
    ok_(__FILE__, Line)(Fdi != NULL, "FDICreate failed\n");
    Ret = FDICopy(Fdi, Name, Path, 0, Notify, NULL, NULL);
    ok_(__FILE__, Line)(Ret == Good, "FDICopy returned %d, error %d\n", Ret, Error.erfOper);
    if (!Good)
        Total -= Blocks[2]->Expanded;
    ok_(__FILE__, Line)((UINT)s_Output.Position == Total, "%ld bytes, not %u\n", s_Output.Position, Total);
    /* All of them have the same text */
    for (i = 0; i < Total && s_Output.Data[i] == Expected[i % Blocks[0]->Expanded]; i++) ;
    ok_(__FILE__, Line)(i == Total, "wrong byte at %u\n", i);
    FDIDestroy(Fdi);
    ok_(__FILE__, Line)(s_Allocations == 0, "%d blocks are left\n", (int)s_Allocations);
    HeapFree(GetProcessHeap(), 0, s_Output.Data);
    HeapFree(GetProcessHeap(), 0, s_Cabinet.Data);
}

static void TestFolders(void)
{
    static const USHORT Methods[] = { 0, 1, 2 | (1 << 4) | (10 << 8), 3 | (15 << 8) };
    static const USHORT NoWindow[] = { 0, 0, 2 | (1 << 4) | (9 << 8), 3 | (14 << 8) };
    static PACKED_BLOCK Packed[4];
    PACKED_BLOCK *Blocks[3];
    USHORT Compression[3];
    UINT i;

    /* The same 1000 bytes in four ways. The MSZIP decoder is left with bits of its last byte */
    FillPlain();
    Match(900, 100, 7);
    Packed[0].Length = Packed[0].Expanded = 1000;
    memcpy(Packed[0].Data, s_Plain, 1000);
    ZipStart(&Packed[1], 1000);
    ZipStored(s_Plain, 999, FALSE);
    ZipBits(1, 1);
    ZipBits(1, 2);
    ZipCode(0x30 + s_Plain[999], 8);
    ZipCode(0, 7);
    ZipBits(0x7FFFFFFF, 31);
    QuantumStart();
    QuantumFrame();
    QuantumLiterals(s_Plain, 1000);
    QuantumEnd(&Packed[2], 1000);
    s_Aligned = FALSE;
    LzxFrame(&Packed[3], 1000);
    LzxBits(0, 1);
    LzxBlock(1000);
    LzxLiterals(s_Plain, 1000);

    for (i = 0; i < 4 * 4 * 4; i++)
    {
        UINT Method[] = { i / 16, i / 4 % 4, i % 4 }, k;

        winetest_push_context("methods %u %u %u", Method[0], Method[1], Method[2]);
        for (k = 0; k < 3; k++)
        {
            Blocks[k] = &Packed[Method[k]];
            Compression[k] = Methods[Method[k]];
        }
        ExtractFolders(__LINE__, Compression, Blocks, s_Plain, TRUE);
        if (NoWindow[Method[2]])
        {
            Compression[2] = NoWindow[Method[2]];
            ExtractFolders(__LINE__, Compression, Blocks, s_Plain, FALSE);
        }
        winetest_pop_context();
    }
}

/* A match before the first literal: there is nothing yet, also behind another folder with the same method */
static void TestEmptyWindow(void)
{
    static const USHORT Methods[] = { 2 | (1 << 4) | (10 << 8), 3 | (15 << 8) };
    static PACKED_BLOCK Packed[2];
    PACKED_BLOCK *Blocks[3];
    USHORT Compression[3];
    UINT i, k;

    FillPlain();
    memset(s_Plain, 0, 30);
    QuantumStart();
    QuantumFrame();
    QuantumMatch(30, 500);
    QuantumLiterals(s_Plain + 30, 970);
    QuantumEnd(&Packed[0], 1000);
    s_Aligned = FALSE;
    LzxFrame(&Packed[1], 1000);
    LzxBits(0, 1);
    LzxBlock(1000);
    LzxMatch(30, 32000);
    LzxLiterals(s_Plain + 30, 970);

    for (i = 0; i < 2; i++)
    {
        winetest_push_context("empty window, method %u", i);
        Extract(__LINE__, Methods[i], &Packed[i], 1, s_Plain);
        for (k = 0; k < 3; k++)
        {
            Blocks[k] = &Packed[i];
            Compression[k] = Methods[i];
        }
        ExtractFolders(__LINE__, Compression, Blocks, s_Plain, TRUE);
        winetest_pop_context();
    }
}

START_TEST(FdiBounds)
{
    TestZip();
    TestLzx();
    TestQuantum();
    TestFolders();
    TestEmptyWindow();
}
