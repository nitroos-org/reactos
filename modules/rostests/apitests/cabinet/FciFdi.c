/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     What FCI packs, FDICopy unpacks byte for byte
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

/* Files by name, in memory */
typedef struct
{
    char Name[64];
    PUCHAR Data;
    ULONG Size, Allocated;
} FILE_DATA;

typedef struct
{
    FILE_DATA *File;
    ULONG Position;
} OPEN_FILE;

static FILE_DATA s_Files[64];
static UINT s_Temp;

static void * __cdecl MemAlloc(ULONG Size) { return HeapAlloc(GetProcessHeap(), 0, Size); }
static void __cdecl MemFree(void *Memory) { HeapFree(GetProcessHeap(), 0, Memory); }

static FILE_DATA *Find(const char *Name, BOOL Create)
{
    FILE_DATA *Free = NULL;
    UINT i;

    for (i = 0; i < _countof(s_Files); i++)
    {
        if (!strcmp(s_Files[i].Name, Name))
            return &s_Files[i];
        if (!s_Files[i].Name[0] && !Free)
            Free = &s_Files[i];
    }
    if (!Create || !Free)
        return NULL;
    lstrcpynA(Free->Name, Name, sizeof(Free->Name));
    return Free;
}

static void Remove(FILE_DATA *File)
{
    HeapFree(GetProcessHeap(), 0, File->Data);
    memset(File, 0, sizeof(*File));
}

static INT_PTR __cdecl MemOpen(char *Name, int Flags, int Mode)
{
    FILE_DATA *File = Find(Name, (Flags & _O_CREAT) != 0);
    OPEN_FILE *Open;

    if (!File)
        return -1;
    if (Flags & _O_TRUNC)
        File->Size = 0;
    Open = HeapAlloc(GetProcessHeap(), 0, sizeof(*Open));
    Open->File = File;
    Open->Position = 0;
    return (INT_PTR)Open;
}

static UINT __cdecl MemRead(INT_PTR Handle, void *Buffer, UINT Size)
{
    OPEN_FILE *Open = (OPEN_FILE *)Handle;

    Size = min(Size, Open->File->Size - min(Open->Position, Open->File->Size));
    memcpy(Buffer, Open->File->Data + Open->Position, Size);
    Open->Position += Size;
    return Size;
}

static UINT __cdecl MemWrite(INT_PTR Handle, void *Buffer, UINT Size)
{
    OPEN_FILE *Open = (OPEN_FILE *)Handle;
    FILE_DATA *File = Open->File;

    if (Open->Position + Size > File->Allocated)
    {
        ULONG Allocated = max(2 * File->Allocated, Open->Position + Size);
        PUCHAR Data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Allocated);

        if (!Data)
            return ~0u;
        memcpy(Data, File->Data, File->Size);
        HeapFree(GetProcessHeap(), 0, File->Data);
        File->Data = Data;
        File->Allocated = Allocated;
    }
    memcpy(File->Data + Open->Position, Buffer, Size);
    Open->Position += Size;
    File->Size = max(File->Size, Open->Position);
    return Size;
}

static int __cdecl MemClose(INT_PTR Handle)
{
    HeapFree(GetProcessHeap(), 0, (void *)Handle);
    return 0;
}

static LONG __cdecl MemSeek(INT_PTR Handle, LONG Distance, int From)
{
    OPEN_FILE *Open = (OPEN_FILE *)Handle;

    Open->Position = Distance + (From == SEEK_SET ? 0 : From == SEEK_CUR ? Open->Position : Open->File->Size);
    return Open->Position;
}

/* The same for FCI */
static INT_PTR __cdecl FciOpen(char *Name, int Flags, int Mode, int *Error, void *Context) { return MemOpen(Name, Flags, Mode); }
static UINT __cdecl FciRead(INT_PTR File, void *Buffer, UINT Size, int *Error, void *Context) { return MemRead(File, Buffer, Size); }
static UINT __cdecl FciWrite(INT_PTR File, void *Buffer, UINT Size, int *Error, void *Context) { return MemWrite(File, Buffer, Size); }
static int __cdecl FciClose(INT_PTR File, int *Error, void *Context) { return MemClose(File); }
static LONG __cdecl FciSeek(INT_PTR File, LONG Distance, int From, int *Error, void *Context) { return MemSeek(File, Distance, From); }

static int __cdecl FciDelete(char *Name, int *Error, void *Context)
{
    FILE_DATA *File = Find(Name, FALSE);

    if (File)
        Remove(File);
    return File ? 0 : -1;
}

static int __cdecl Placed(PCCAB Cab, char *Name, LONG Size, BOOL Continuation, void *Context) { return 0; }
static LONG __cdecl Status(UINT Type, ULONG Count1, ULONG Count2, void *Context) { return 0; }

static BOOL __cdecl TempName(char *Name, int Size, void *Context)
{
    sprintf(Name, "temp%u", s_Temp++);
    return TRUE;
}

static BOOL __cdecl NextCabinet(PCCAB Cab, ULONG Size, void *Context)
{
    ok(FALSE, "A second cabinet\n");
    return FALSE;
}

static INT_PTR __cdecl OpenInfo(char *Name, USHORT *Date, USHORT *Time, USHORT *Attributes, int *Error, void *Context)
{
    *Date = *Time = 0x21;
    *Attributes = 0x20;
    return MemOpen(Name, _O_RDONLY, 0);
}

static INT_PTR __cdecl Notify(FDINOTIFICATIONTYPE Type, PFDINOTIFICATION Data)
{
    char Name[80];

    if (Type == fdintCOPY_FILE)
    {
        sprintf(Name, "out-%s", Data->psz1);
        return MemOpen(Name, _O_CREAT | _O_TRUNC, 0);
    }
    if (Type == fdintCLOSE_FILE_INFO)
    {
        MemClose(Data->hf);
        return TRUE;
    }
    return 0;
}

static void TestRoundTrip(TCOMP Compression, const char *What)
{
    static const ULONG Sizes[] = { 1, 100, 32767, 32768, 32769, 65536, 300000 };
    char Name[32], Other[40], Cabinet[] = "test.cab", Path[] = "";
    FILE_DATA *File, *Out;
    INT_PTR Handle;
    ULONG i, k, Kind, Value = 1;
    HFCI Fci;
    HFDI Fdi;
    CCAB Cab;
    ERF Error;
    BOOL Ret;

    memset(&Cab, 0, sizeof(Cab));
    Cab.cb = Cab.cbFolderThresh = 0x7FFFFFFF;
    lstrcpyA(Cab.szCab, Cabinet);
    memset(&Error, 0, sizeof(Error));
    Fci = FCICreate(&Error, Placed, MemAlloc, MemFree, FciOpen, FciRead, FciWrite, FciClose, FciSeek, FciDelete, TempName, &Cab, NULL);
    ok(Fci != NULL, "FCICreate failed, error %d\n", Error.erfOper);
    if (!Fci)
        return;

    /* Zeros, words that come again, and noise */
    for (i = 0; i < _countof(Sizes) * 3; i++)
    {
        PUCHAR Data = HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, Sizes[i / 3]);

        Kind = i % 3;
        for (k = 0; Kind && k < Sizes[i / 3]; k++)
        {
            if (Kind == 2 || k % 7 == 0)
                Value = Value * 1103515245 + 12345;
            Data[k] = Kind == 2 ? (UCHAR)(Value >> 16) : (UCHAR)("abcdefg"[k % 7] + ((Value >> 16) & 15));
        }
        sprintf(Name, "%lu-%lu", Sizes[i / 3], Kind);
        Handle = MemOpen(Name, _O_CREAT | _O_TRUNC, 0);
        MemWrite(Handle, Data, Sizes[i / 3]);
        MemClose(Handle);
        HeapFree(GetProcessHeap(), 0, Data);
        Ret = FCIAddFile(Fci, Name, Name, FALSE, NextCabinet, Status, OpenInfo, Compression);
        ok(Ret, "%s, %s: FCIAddFile failed, error %d\n", What, Name, Error.erfOper);
    }
    Ret = FCIFlushCabinet(Fci, FALSE, NextCabinet, Status);
    ok(Ret, "%s: FCIFlushCabinet failed, error %d\n", What, Error.erfOper);
    FCIDestroy(Fci);

    memset(&Error, 0, sizeof(Error));
    Fdi = FDICreate(MemAlloc, MemFree, MemOpen, MemRead, MemWrite, MemClose, MemSeek, cpuUNKNOWN, &Error);
    ok(Fdi != NULL, "FDICreate failed\n");
    Ret = FDICopy(Fdi, Cabinet, Path, 0, Notify, NULL, NULL);
    ok(Ret, "%s: FDICopy failed, error %d\n", What, Error.erfOper);
    FDIDestroy(Fdi);

    for (i = 0; i < _countof(Sizes) * 3; i++)
    {
        sprintf(Name, "%lu-%lu", Sizes[i / 3], i % 3);
        sprintf(Other, "out-%s", Name);
        File = Find(Name, FALSE);
        Out = Find(Other, FALSE);
        ok(File && Out && File->Size == Out->Size && !memcmp(File->Data, Out->Data, File->Size), "%s, %s: not the same\n", What, Name);
    }
    for (i = 0; i < _countof(s_Files); i++)
        Remove(&s_Files[i]);
}

START_TEST(FciFdi)
{
    TestRoundTrip(tcompTYPE_NONE, "not compressed");
    TestRoundTrip(tcompTYPE_MSZIP, "MSZIP");
}
