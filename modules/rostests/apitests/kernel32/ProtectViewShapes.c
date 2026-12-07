/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     VirtualProtect over a range that does not lie inside one allocation
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Windows Server 2022 (measured, 64-bit and 32-bit callers) refuses with STATUS_CONFLICTING_ADDRESSES and
 * changes nothing for every range [the last page of A, the first page of B]
 * with A and B neighbouring regions of any two of these kinds: free, reserved, private, a view of a data file, a view
 * of a second data file, a view of the paging file, an image view (A image: B not an image). The same for a range that
 * runs from the middle of a view through three free granules. A range inside one view, or a whole view, is served.
 * The regions are 128 KB blocks on 128 KB boundaries so that the test does not depend on how a 32-bit program may
 * choose a mapping base.
 */

#include "precomp.h"

#include <ndk/mmfuncs.h>

#define PG 4096
#define GR 0x10000
#define VG 0x20000
#define EV(h) ((PUCHAR)(((ULONG_PTR)(h) + GR + 0x1FFFF) & ~(ULONG_PTR)0x1FFFF))

#ifdef _WIN64
#define MACHINE_NATIVE IMAGE_FILE_MACHINE_AMD64
#else
#define MACHINE_NATIVE IMAGE_FILE_MACHINE_I386
#endif

enum { K_FREE, K_RES, K_PRIV, K_FILE, K_FILE2, K_PF, K_IMG, K_MAX };
static const char *KindName[K_MAX] = { "free", "reserved", "private", "fileview", "fileview2", "pfview", "imageview" };
static HANDLE SecFile, SecFile2, SecPf, SecImg;
static SIZE_T ImgSize;

/* Creates a region of the kind at Addr; returns its size, 0 when it could not be made */
static SIZE_T
Make(int Kind, PUCHAR Addr)
{
    PVOID Ptr = NULL;

    switch (Kind)
    {
        case K_FREE:
            return VG;
        case K_RES:
            Ptr = VirtualAlloc(Addr, VG, MEM_RESERVE, PAGE_READWRITE);
            break;
        case K_PRIV:
            Ptr = VirtualAlloc(Addr, VG, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
            if (Ptr) memset(Ptr, 1, VG);
            break;
        case K_FILE:
            Ptr = MapViewOfFileEx(SecFile, FILE_MAP_WRITE, 0, 0, VG, Addr);
            if (Ptr) memset(Ptr, 1, VG);
            break;
        case K_FILE2:
            Ptr = MapViewOfFileEx(SecFile2, FILE_MAP_WRITE, 0, 0, VG, Addr);
            if (Ptr) memset(Ptr, 1, VG);
            break;
        case K_PF:
            Ptr = MapViewOfFileEx(SecPf, FILE_MAP_WRITE, 0, 0, VG, Addr);
            if (Ptr) memset(Ptr, 1, VG);
            break;
        case K_IMG:
            if (!SecImg) return 0;
            Ptr = MapViewOfFileEx(SecImg, FILE_MAP_READ, 0, 0, 0, Addr);
            break;
    }
    if (Ptr != Addr)
    {
        trace("Could not make %s at %p: %p, error %lu\n", KindName[Kind], Addr, Ptr, GetLastError());
        if (Ptr)
            UnmapViewOfFile(Ptr);
        return 0;
    }
    return (Kind == K_IMG) ? ImgSize : VG;
}

static VOID
Unmake(int Kind, PUCHAR Addr)
{
    if (Kind == K_RES || Kind == K_PRIV)
        VirtualFree(Addr, 0, MEM_RELEASE);
    else if (Kind != K_FREE)
        UnmapViewOfFile(Addr);
}

typedef struct { DWORD State, Type, Protect; } PAGE_STATE;

static PAGE_STATE
PageState(PUCHAR Addr)
{
    MEMORY_BASIC_INFORMATION Info;
    PAGE_STATE Page = { 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF };

    if (VirtualQuery(Addr, &Info, sizeof(Info)) == sizeof(Info))
    {
        Page.State = Info.State;
        Page.Type = Info.Type;
        Page.Protect = (Info.State == MEM_COMMIT) ? Info.Protect : 0;
    }
    return Page;
}

static PUCHAR
Hole(SIZE_T Size)
{
    PUCHAR Ptr = VirtualAlloc(NULL, Size, MEM_RESERVE, PAGE_NOACCESS);

    if (Ptr)
        VirtualFree(Ptr, 0, MEM_RELEASE);
    return Ptr;
}

/* Refused: STATUS_CONFLICTING_ADDRESSES, the base and size as given, and no page changes (the old protection that
 * Windows writes for a refused call is checked by ntdll_apitest NtProtectOldProtection) */
static VOID
CheckRefused(PCSTR What, PUCHAR Base, SIZE_T Size, ULONG Protect, PUCHAR P1, PUCHAR P2)
{
    PAGE_STATE B1 = PageState(P1), B2 = P2 ? PageState(P2) : B1, A1, A2;
    PVOID Address = Base;
    SIZE_T RegionSize = Size;
    ULONG Old = 0xDEADBEEF;
    NTSTATUS Status;

    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Address, &RegionSize, Protect, &Old);
    ok(Status == STATUS_CONFLICTING_ADDRESSES, "%s prot 0x%lx: status 0x%lx\n", What, Protect, Status);
    ok(Address == Base && RegionSize == Size, "%s prot 0x%lx: base %p size 0x%Ix handed back\n",
       What, Protect, Address, RegionSize);
    A1 = PageState(P1);
    A2 = P2 ? PageState(P2) : A1;
    ok(!memcmp(&A1, &B1, sizeof(A1)) && !memcmp(&A2, &B2, sizeof(A2)),
       "%s prot 0x%lx: protection of the pages changed: 0x%lx -> 0x%lx, 0x%lx -> 0x%lx\n",
       What, Protect, B1.Protect, A1.Protect, B2.Protect, A2.Protect);
}

static VOID
TestShape(int a, int b, ULONG Protect)
{
    char What[64];
    PUCHAR H, A, B;
    SIZE_T SizeA, SizeB;

    StringCchPrintfA(What, sizeof(What), "%s>%s", KindName[a], KindName[b]);
    if (a == K_IMG && b == K_IMG)
        return;
    H = Hole(12 * GR);
    if (!H)
    {
        skip("%s: no address range\n", What);
        return;
    }
    A = EV(H);
    SizeA = Make(a, A);
    if (!SizeA)
    {
        skip("%s: could not make the first region\n", What);
        return;
    }
    B = A + SizeA;
    if (((ULONG_PTR)B % GR) && b != K_FREE)
    {
        skip("%s: the first region ends at %p, not on a granule\n", What, B);
        Unmake(a, A);
        return;
    }
    SizeB = (b == K_FREE) ? VG : Make(b, B);
    if (!SizeB)
    {
        skip("%s: could not make the second region\n", What);
        Unmake(a, A);
        return;
    }

    CheckRefused(What, B - PG, 2 * PG, Protect, B - PG, B);

    if (b != K_FREE)
        Unmake(b, B);
    Unmake(a, A);
}

/* The range runs from the middle of a view through three free granules, or starts in free memory before it */
static VOID
TestExtras(HANDLE Section, PCSTR What, BOOL Applies)
{
    PUCHAR H, View;
    DWORD Old;
    PVOID Address;
    SIZE_T Size;
    ULONG OldNt;
    NTSTATUS Status;
    char Text[64];

    H = Hole(12 * GR);
    if (!H)
        return;
    View = MapViewOfFileEx(Section, FILE_MAP_WRITE, 0, 0, GR, EV(H));
    if (!View)
    {
        skip("%s: no view: %lu\n", What, GetLastError());
        return;
    }
    memset(View, 1, GR);

    /* inside the view and the whole view are served, and report the real old protection */
    Address = View + PG;
    Size = 2 * PG;
    OldNt = 0xDEADBEEF;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Address, &Size, PAGE_READONLY, &OldNt);
    ok(Status == STATUS_SUCCESS, "%s inside: status 0x%lx\n", What, Status);
    ok(OldNt == PAGE_READWRITE, "%s inside: old protection 0x%lx\n", What, OldNt);
    /* A change of a paging file view is not applied yet (a separate known difference): not checked for it */
    ok(!Applies || (PageState(View + PG).Protect == PAGE_READONLY && PageState(View + 2 * PG).Protect == PAGE_READONLY),
       "%s inside: protection not changed\n", What);
    ok(VirtualProtect(View, GR, PAGE_READWRITE, &Old), "%s whole view: error %lu\n", What, GetLastError());
    ok(PageState(View + GR - PG).Protect == PAGE_READWRITE, "%s whole view: last page 0x%lx\n",
       What, PageState(View + GR - PG).Protect);

    StringCchPrintfA(Text, sizeof(Text), "%s mid>3 free granules", What);
    CheckRefused(Text, View + 8 * PG, 3 * GR, PAGE_READONLY, View + GR - PG, View + GR);
    StringCchPrintfA(Text, sizeof(Text), "%s free before the view", What);
    CheckRefused(Text, View - PG, 2 * PG, PAGE_READONLY, View - PG, View);

    UnmapViewOfFile(View);
}

static HANDLE
MakeFileSection(PCWSTR Prefix)
{
    WCHAR Dir[MAX_PATH], Path[MAX_PATH];
    static UCHAR Data[VG];
    HANDLE File, Section;
    DWORD Written;

    GetTempPathW(RTL_NUMBER_OF(Dir), Dir);
    GetTempFileNameW(Dir, Prefix, 0, Path);
    File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return NULL;
    WriteFile(File, Data, sizeof(Data), &Written, NULL);
    Section = CreateFileMappingW(File, NULL, PAGE_READWRITE, 0, 0, NULL);
    CloseHandle(File);
    return Section;
}

/* An image of the system directory whose SizeOfImage is a multiple of 128 KB, so that the next block is adjacent */
static VOID
FindImage(VOID)
{
    WCHAR Dir[MAX_PATH], Pattern[MAX_PATH], Path[MAX_PATH];
    WIN32_FIND_DATAW Data;
    HANDLE Find;

    GetSystemDirectoryW(Dir, RTL_NUMBER_OF(Dir));
    StringCchPrintfW(Pattern, RTL_NUMBER_OF(Pattern), L"%ls\\*.dll", Dir);
    Find = FindFirstFileW(Pattern, &Data);
    if (Find == INVALID_HANDLE_VALUE)
        return;
    do
    {
        HANDLE File;
        UCHAR Header[1024];
        DWORD Read;
        IMAGE_DOS_HEADER *Dos = (IMAGE_DOS_HEADER *)Header;
        IMAGE_NT_HEADERS *Nt;

        if (Data.nFileSizeHigh || Data.nFileSizeLow > 0x100000)
            continue;
        StringCchPrintfW(Path, RTL_NUMBER_OF(Path), L"%ls\\%ls", Dir, Data.cFileName);
        File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (File == INVALID_HANDLE_VALUE)
            continue;
        if (!ReadFile(File, Header, sizeof(Header), &Read, NULL) || Read < sizeof(Header) ||
            Dos->e_magic != IMAGE_DOS_SIGNATURE || Dos->e_lfanew <= 0 ||
            Dos->e_lfanew > (LONG)(sizeof(Header) - sizeof(IMAGE_NT_HEADERS)))
        {
            CloseHandle(File);
            continue;
        }
        Nt = (IMAGE_NT_HEADERS *)(Header + Dos->e_lfanew);
        if (Nt->Signature == IMAGE_NT_SIGNATURE && Nt->FileHeader.Machine == MACHINE_NATIVE &&
            Nt->OptionalHeader.SizeOfImage && (Nt->OptionalHeader.SizeOfImage % VG) == 0 &&
            Nt->OptionalHeader.SizeOfImage <= 4 * GR)
        {
            SecImg = CreateFileMappingW(File, NULL, PAGE_READONLY | SEC_IMAGE, 0, 0, NULL);
            if (SecImg)
            {
                ImgSize = Nt->OptionalHeader.SizeOfImage;
                CloseHandle(File);
                break;
            }
        }
        CloseHandle(File);
    } while (FindNextFileW(Find, &Data));
    FindClose(Find);
}

/*
 * Ranges inside ONE image view (Windows Server 2022, measured, 64-bit and 32-bit callers, the program's own exe, a system
 * DLL and a DLL with sections of different protections): any range from the headers or a section on through the next
 * sections is served; the new protection applies to every committed page of the range, the old protection is that of
 * the first page, and nothing else changes. A range that runs past the end of the image is STATUS_CONFLICTING_ADDRESSES and
 * changes nothing. (Pages between sections of an image with 64 KB section alignment are reserved: a range that includes
 * them is STATUS_NOT_COMMITTED; no test image here has them.)
 */
typedef struct { DWORD State, Protect; } PAGE_INFO;

static SIZE_T
ReadPages(PUCHAR View, SIZE_T Size, PAGE_INFO *Pages)
{
    SIZE_T i, n = Size / PG;

    for (i = 0; i < n; i++)
    {
        MEMORY_BASIC_INFORMATION Info;

        Pages[i].State = 0;
        Pages[i].Protect = 0;
        if (VirtualQuery(View + i * PG, &Info, sizeof(Info)) == sizeof(Info))
        {
            Pages[i].State = Info.State;
            Pages[i].Protect = Info.Protect;
        }
    }
    return n;
}

static VOID
ImageCall(PCWSTR Path, PCSTR Case, SIZE_T From, SIZE_T Length, ULONG Protect, BOOL Succeeds)
{
    static PAGE_INFO Before[0x1000], After[0x1000];
    HANDLE File, Map;
    PUCHAR View;
    PIMAGE_NT_HEADERS Nt;
    SIZE_T Size, i, n;
    PVOID Address;
    SIZE_T RegionSize;
    ULONG Old = 0xDEADBEEF;
    NTSTATUS Status;

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    Map = CreateFileMappingW(File, NULL, PAGE_READONLY | SEC_IMAGE, 0, 0, NULL);
    CloseHandle(File);
    if (!Map)
        return;
    View = MapViewOfFile(Map, FILE_MAP_READ, 0, 0, 0);
    if (!View)
    {
        CloseHandle(Map);
        return;
    }
    Nt = (PIMAGE_NT_HEADERS)(View + ((PIMAGE_DOS_HEADER)View)->e_lfanew);
    Size = Nt->OptionalHeader.SizeOfImage;
    if (Size / PG > RTL_NUMBER_OF(Before))
    {
        skip("%ls: the image is too large\n", Path);
        goto Done;
    }
    n = ReadPages(View, Size, Before);

    Address = View + From;
    RegionSize = Length;
    Status = NtProtectVirtualMemory(NtCurrentProcess(), &Address, &RegionSize, Protect, &Old);
    ReadPages(View, Size, After);

    if (Succeeds)
    {
        ok(Status == STATUS_SUCCESS, "%ls %s prot 0x%lx: status 0x%lx\n", Path, Case, Protect, Status);
        ok(Old == Before[From / PG].Protect, "%ls %s prot 0x%lx: old protection 0x%lx, first page had 0x%lx\n",
           Path, Case, Protect, Old, Before[From / PG].Protect);
    }
    else
    {
        ok(Status == STATUS_CONFLICTING_ADDRESSES, "%ls %s prot 0x%lx: status 0x%lx\n", Path, Case, Protect, Status);
    }
    for (i = 0; i < n; i++)
    {
        BOOL InRange = Succeeds && (i * PG >= From) && (i * PG < From + Length);
        DWORD Expected = (InRange && Before[i].State == MEM_COMMIT) ? Protect : Before[i].Protect;

        if (After[i].State != Before[i].State || After[i].Protect != Expected)
        {
            ok(0, "%ls %s prot 0x%lx: page %Ix is 0x%lx/0x%lx, expected 0x%lx/0x%lx\n", Path, Case, Protect, i,
               After[i].State, After[i].Protect, Before[i].State, Expected);
            break;
        }
    }
Done:
    UnmapViewOfFile(View);
    CloseHandle(Map);
}

static VOID
TestImageSections(PCWSTR Path)
{
    static const ULONG Protects[] = { PAGE_READONLY, PAGE_WRITECOPY, PAGE_READWRITE | PAGE_GUARD };
    HANDLE File, Map;
    PUCHAR View;
    PIMAGE_NT_HEADERS Nt;
    PIMAGE_SECTION_HEADER Section;
    SIZE_T Va[64], End[64], Size, Mid0, Mid1;
    int n, i;
    ULONG p;
    char Case[64];

    File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (File == INVALID_HANDLE_VALUE)
        return;
    Map = CreateFileMappingW(File, NULL, PAGE_READONLY | SEC_IMAGE, 0, 0, NULL);
    CloseHandle(File);
    View = Map ? MapViewOfFile(Map, FILE_MAP_READ, 0, 0, 0) : NULL;
    if (!View)
    {
        if (Map) CloseHandle(Map);
        return;
    }
    Nt = (PIMAGE_NT_HEADERS)(View + ((PIMAGE_DOS_HEADER)View)->e_lfanew);
    Section = IMAGE_FIRST_SECTION(Nt);
    n = min(Nt->FileHeader.NumberOfSections, 64);
    Size = Nt->OptionalHeader.SizeOfImage;
    for (i = 0; i < n; i++)
    {
        SIZE_T VSize = Section[i].Misc.VirtualSize ? Section[i].Misc.VirtualSize : Section[i].SizeOfRawData;

        Va[i] = Section[i].VirtualAddress;
        End[i] = Va[i] + ((VSize + PG - 1) & ~(SIZE_T)(PG - 1));
    }
    UnmapViewOfFile(View);
    CloseHandle(Map);
    trace("%ls: %d sections, SizeOfImage 0x%Ix\n", Path, n, Size);
    if (n < 2 || End[n - 1] != Size)
    {
        skip("%ls: the image has gaps or too few sections\n", Path);
        return;
    }

    for (p = 0; p < RTL_NUMBER_OF(Protects); p++)
    {
        ULONG Prot = Protects[p];

        ImageCall(Path, "headers+first section", 0, Va[0] + PG, Prot, TRUE);
        ImageCall(Path, "whole image", 0, Size, Prot, TRUE);
        ImageCall(Path, "last section's last page and past the end", End[n - 1] - PG, 3 * PG, Prot, FALSE);
        for (i = 0; i < n; i++)
        {
            StringCchPrintfA(Case, sizeof(Case), "inside section %d", i);
            ImageCall(Path, Case, Va[i], min(2 * PG, End[i] - Va[i]), Prot, TRUE);
            if (i + 1 < n)
            {
                Mid0 = Va[i] + (((End[i] - Va[i]) / 2) & ~(SIZE_T)(PG - 1));
                Mid1 = Va[i + 1] + (((End[i + 1] - Va[i + 1]) / 2) & ~(SIZE_T)(PG - 1));
                StringCchPrintfA(Case, sizeof(Case), "middle of section %d to middle of %d", i, i + 1);
                ImageCall(Path, Case, Mid0, Mid1 + PG - Mid0, Prot, TRUE);
            }
            if (i + 2 < n)
            {
                Mid0 = Va[i] + (((End[i] - Va[i]) / 2) & ~(SIZE_T)(PG - 1));
                Mid1 = Va[i + 2] + (((End[i + 2] - Va[i + 2]) / 2) & ~(SIZE_T)(PG - 1));
                StringCchPrintfA(Case, sizeof(Case), "middle of section %d to middle of %d", i, i + 2);
                ImageCall(Path, Case, Mid0, Mid1 + PG - Mid0, Prot, TRUE);
            }
        }
    }
}

START_TEST(ProtectViewShapes)
{
    static const ULONG Protects[] = { PAGE_READONLY, PAGE_NOACCESS };
    int a, b;
    ULONG p;

    SecFile = MakeFileSection(L"pv1");
    SecFile2 = MakeFileSection(L"pv2");
    SecPf = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, VG, NULL);
    ok(SecFile && SecFile2 && SecPf, "The sections were not made: %p %p %p\n", SecFile, SecFile2, SecPf);
    if (!SecFile || !SecFile2 || !SecPf)
        return;
    FindImage();
    trace("image section %p, SizeOfImage 0x%Ix\n", SecImg, ImgSize);

    for (p = 0; p < RTL_NUMBER_OF(Protects); p++)
        for (a = 0; a < K_MAX; a++)
            for (b = 0; b < K_MAX; b++)
                TestShape(a, b, Protects[p]);

    TestExtras(SecFile, "file view", TRUE);
    TestExtras(SecPf, "paging file view", FALSE);

    {
        WCHAR Path[MAX_PATH];

        GetModuleFileNameW(NULL, Path, RTL_NUMBER_OF(Path));
        TestImageSections(Path);
        GetSystemDirectoryW(Path, RTL_NUMBER_OF(Path));
        StringCchCatW(Path, RTL_NUMBER_OF(Path), L"\\kernel32.dll");
        TestImageSections(Path);
    }

    CloseHandle(SecFile);
    CloseHandle(SecFile2);
    CloseHandle(SecPf);
    if (SecImg)
        CloseHandle(SecImg);
}
