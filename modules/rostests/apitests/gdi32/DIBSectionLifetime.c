/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     DIB sections used the way programs use them: their bits are the program's to read and write while the
 *              bitmap lives, drawing reaches them, and deleting the bitmap or ending the process gives everything back
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define DIB_CX 64
#define DIB_CY 32

#ifndef MEM_RESET_UNDO
#define MEM_RESET_UNDO 0x1000000
#endif

static
HBITMAP
MakeDib(HDC hdc, HANDLE hSection, DWORD dwOffset, PDWORD *ppBits)
{
    BITMAPINFO bmi;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = DIB_CX;
    bmi.bmiHeader.biHeight = -DIB_CY;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    *ppBits = NULL;
    return CreateDIBSection(hdc, &bmi, DIB_RGB_COLORS, (PVOID *)ppBits, hSection, dwOffset);
}

/* Bits written by the program are what drawing sees, and drawing is what the program reads */
static
void
DrawAndRead(HDC hdcMem, HBITMAP hbm, PDWORD pBits, PCSTR Name)
{
    HGDIOBJ hOld;
    HBRUSH hbr;
    RECT rc = { 0, 0, DIB_CX, DIB_CY };
    COLORREF c;

    pBits[0] = 0x00123456;
    pBits[DIB_CX * DIB_CY - 1] = 0x00ABCDEF;

    hOld = SelectObject(hdcMem, hbm);
    ok(hOld != NULL, "%s: SelectObject failed\n", Name);
    c = GetPixel(hdcMem, 0, 0);
    ok(c == RGB(0x12, 0x34, 0x56), "%s: pixel (0,0) is %06lx\n", Name, c);
    c = GetPixel(hdcMem, DIB_CX - 1, DIB_CY - 1);
    ok(c == RGB(0xAB, 0xCD, 0xEF), "%s: last pixel is %06lx\n", Name, c);

    hbr = CreateSolidBrush(RGB(0x10, 0x20, 0x30));
    FillRect(hdcMem, &rc, hbr);
    DeleteObject(hbr);
    GdiFlush();
    ok(pBits[DIB_CX + 1] == 0x00102030, "%s: bits after FillRect are %08lx\n", Name, pBits[DIB_CX + 1]);

    SetPixel(hdcMem, 3, 2, RGB(0x01, 0x02, 0x03));
    GdiFlush();
    ok(pBits[2 * DIB_CX + 3] == 0x00010203, "%s: bits after SetPixel are %08lx\n", Name, pBits[2 * DIB_CX + 3]);

    SelectObject(hdcMem, hOld);
}

static
void
GetSetDIBits(HDC hdc, HBITMAP hbm, PDWORD pBits)
{
    BITMAPINFO bmi;
    DWORD Buffer[DIB_CX * DIB_CY];
    int Lines;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = DIB_CX;
    bmi.bmiHeader.biHeight = -DIB_CY;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    pBits[5] = 0x00556677;
    Lines = GetDIBits(hdc, hbm, 0, DIB_CY, Buffer, &bmi, DIB_RGB_COLORS);
    ok(Lines == DIB_CY, "GetDIBits returned %d\n", Lines);
    ok(Buffer[5] == 0x00556677, "GetDIBits gave %08lx\n", Buffer[5]);

    Buffer[7] = 0x00998877;
    Lines = SetDIBits(hdc, hbm, 0, DIB_CY, Buffer, &bmi, DIB_RGB_COLORS);
    ok(Lines == DIB_CY, "SetDIBits returned %d\n", Lines);
    GdiFlush();
    ok(pBits[7] == 0x00998877, "SetDIBits wrote %08lx\n", pBits[7]);
}

/* A section of the paging file, or of a temporary file, of Size bytes */
static
HANDLE
MakeSection(BOOL FileBacked, DWORD Size)
{
    HANDLE hFile = INVALID_HANDLE_VALUE, hMap;
    char Path[MAX_PATH], Name[MAX_PATH];

    if (FileBacked)
    {
        GetTempPathA(sizeof(Path), Path);
        GetTempFileNameA(Path, "dsl", 0, Name);
        hFile = CreateFileA(Name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, NULL);
        ok(hFile != INVALID_HANDLE_VALUE, "CreateFile failed with %lu\n", GetLastError());
        if (hFile == INVALID_HANDLE_VALUE)
            return NULL;
    }
    hMap = CreateFileMappingA(hFile, NULL, PAGE_READWRITE, 0, Size, NULL);
    ok(hMap != NULL, "CreateFileMapping failed with %lu\n", GetLastError());
    /* The mapping keeps the file */
    if (hFile != INVALID_HANDLE_VALUE)
        CloseHandle(hFile);
    return hMap;
}

/*
 * A DIB section on a section, as programs use one: the program writes the bits, drawing reaches them, and a view of its
 * own of the same section shows the same data; after DeleteObject the bitmap's view is gone, the program's view keeps
 * the data and unmaps normally. Measured on Windows 10 19045 for both kinds of section: the bitmap has a view of its
 * own, drawing shows through the program's view, the view is free after DeleteObject, the program's view keeps the data
 */
static
void
SectionViews(HDC hdcMem, BOOL FileBacked, DWORD dwOffset)
{
    const char *Name = FileBacked ? "file section" : "paging file section";
    HANDLE hMap = MakeSection(FileBacked, 0x40000);
    PDWORD pBits, pOwn;
    HBITMAP hbm;
    MEMORY_BASIC_INFORMATION mbi;
    DWORD i;

    if (!hMap)
        return;
    pOwn = MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    ok(pOwn != NULL, "%s: MapViewOfFile failed with %lu\n", Name, GetLastError());
    hbm = MakeDib(NULL, hMap, dwOffset, &pBits);
    ok(hbm != NULL && pBits != NULL, "%s: CreateDIBSection at 0x%lx failed with %lu\n", Name, dwOffset, GetLastError());
    if (hbm && pBits && pOwn)
    {
        ok(VirtualQuery(pBits, &mbi, sizeof(mbi)) == sizeof(mbi), "%s: VirtualQuery failed\n", Name);
        ok(mbi.Type == MEM_MAPPED && mbi.State == MEM_COMMIT && mbi.Protect == PAGE_READWRITE,
           "%s: the bits are type %lx, state %lx, protection %lx\n", Name, mbi.Type, mbi.State, mbi.Protect);
        ok((ULONG_PTR)pBits - (ULONG_PTR)mbi.AllocationBase == (dwOffset & 0xFFFF),
           "%s: the bits are at %p in a view at %p\n", Name, pBits, mbi.AllocationBase);
        ok(mbi.AllocationBase != (PVOID)pOwn, "%s: the bitmap uses the program's own view\n", Name);

        DrawAndRead(hdcMem, hbm, pBits, Name);
        ok(pOwn[dwOffset / 4 + DIB_CX + 1] == 0x00102030, "%s: the program's view has %08lx after FillRect\n", Name,
           pOwn[dwOffset / 4 + DIB_CX + 1]);
        ok(pOwn[dwOffset / 4 + 2 * DIB_CX + 3] == 0x00010203, "%s: the program's view has %08lx after SetPixel\n", Name,
           pOwn[dwOffset / 4 + 2 * DIB_CX + 3]);

        /* Written through the program's view, seen by drawing */
        pOwn[dwOffset / 4 + 4] = 0x00332211;
        {
            HGDIOBJ hOld = SelectObject(hdcMem, hbm);
            COLORREF c = GetPixel(hdcMem, 4, 0);
            ok(c == RGB(0x33, 0x22, 0x11), "%s: GetPixel gives %06lx after a write through the program's view\n", Name, c);
            SelectObject(hdcMem, hOld);
        }

        ok(DeleteObject(hbm), "%s: DeleteObject failed\n", Name);
        hbm = NULL;
        ok(VirtualQuery(pBits, &mbi, sizeof(mbi)) == sizeof(mbi), "%s: VirtualQuery failed\n", Name);
        ok(mbi.State == MEM_FREE, "%s: the bitmap's view is still there after DeleteObject (state %lx)\n", Name,
           mbi.State);
        ok(pOwn[dwOffset / 4 + 2 * DIB_CX + 3] == 0x00010203, "%s: the program's view has %08lx after DeleteObject\n",
           Name, pOwn[dwOffset / 4 + 2 * DIB_CX + 3]);
    }
    if (hbm)
        DeleteObject(hbm);

    /* Several on one section, deleted in another order than made */
    {
        HBITMAP ahbm[8];
        PDWORD apBits[8];

        for (i = 0; i < 8; i++)
        {
            ahbm[i] = MakeDib(NULL, hMap, i * 0x2000, &apBits[i]);
            ok(ahbm[i] != NULL && apBits[i] != NULL, "%s: DIB section %lu failed\n", Name, i);
            if (apBits[i])
                apBits[i][0] = i;
        }
        for (i = 0; i < 8; i++)
        {
            if (pOwn && apBits[i])
                ok(pOwn[i * 0x2000 / 4] == i, "%s: the program's view has %08lx for DIB section %lu\n", Name,
                   pOwn[i * 0x2000 / 4], i);
        }
        for (i = 0; i < 8; i++)
        {
            DWORD j = (i * 5) % 8;
            if (ahbm[j])
                ok(DeleteObject(ahbm[j]), "%s: DeleteObject %lu failed\n", Name, j);
        }
    }

    if (pOwn)
        ok(UnmapViewOfFile(pOwn), "%s: UnmapViewOfFile of the program's view failed with %lu\n", Name, GetLastError());
    CloseHandle(hMap);
}

/* One DIB section into another, both ways */
static
void
BlitBetween(HDC hdc)
{
    HDC hdcA = CreateCompatibleDC(hdc), hdcB = CreateCompatibleDC(hdc);
    PDWORD pA, pB;
    HBITMAP hbmA = MakeDib(hdc, NULL, 0, &pA), hbmB = MakeDib(hdc, NULL, 0, &pB);
    HGDIOBJ hOldA, hOldB;

    ok(hbmA && hbmB && pA && pB, "CreateDIBSection failed\n");
    if (!hbmA || !hbmB || !pA || !pB)
        goto Done;
    pA[10] = 0x00445566;
    hOldA = SelectObject(hdcA, hbmA);
    hOldB = SelectObject(hdcB, hbmB);
    ok(BitBlt(hdcB, 0, 0, DIB_CX, DIB_CY, hdcA, 0, 0, SRCCOPY), "BitBlt A->B failed\n");
    GdiFlush();
    ok(pB[10] == 0x00445566, "B has %08lx\n", pB[10]);
    pB[11] = 0x00112233;
    ok(StretchBlt(hdcA, 0, 0, DIB_CX, DIB_CY, hdcB, 0, 0, DIB_CX, DIB_CY, SRCCOPY), "StretchBlt B->A failed\n");
    GdiFlush();
    ok(pA[11] == 0x00112233, "A has %08lx\n", pA[11]);
    SelectObject(hdcA, hOldA);
    SelectObject(hdcB, hOldB);
Done:
    if (hbmA) ok(DeleteObject(hbmA), "DeleteObject A failed\n");
    if (hbmB) ok(DeleteObject(hbmB), "DeleteObject B failed\n");
    DeleteDC(hdcA);
    DeleteDC(hdcB);
}

/* MEM_RESET and then MEM_RESET_UNDO, on the bits and on other memory (Windows 10 19045: both calls succeed on both) */
static
void
ResetAndUndo(PVOID pMemory, SIZE_T Size, PCSTR Name)
{
    MEMORY_BASIC_INFORMATION mbi;

    ok(VirtualAlloc(pMemory, Size, MEM_RESET, PAGE_READWRITE) == pMemory, "%s: MEM_RESET failed with %lu\n",
       Name, GetLastError());
    ok(VirtualAlloc(pMemory, Size, MEM_RESET_UNDO, PAGE_READWRITE) == pMemory, "%s: MEM_RESET_UNDO failed with %lu\n",
       Name, GetLastError());
    ok(VirtualQuery(pMemory, &mbi, sizeof(mbi)) == sizeof(mbi), "%s: VirtualQuery failed\n", Name);
    ok(mbi.State == MEM_COMMIT && mbi.Protect == PAGE_READWRITE, "%s: state %lx, protection %lx\n",
       Name, mbi.State, mbi.Protect);
}

/* DIB sections until the process has all the GDI objects it may have. Made without a DC, they take every one of them
   (Windows 10 19045: 10000, then NULL with ERROR_INVALID_PARAMETER), and all of them come back */
static
void
UntilTheLimit(void)
{
    enum { MAX_DIBS = 70000 };      /* more than the highest limit */
    HBITMAP *phbm = HeapAlloc(GetProcessHeap(), 0, MAX_DIBS * sizeof(*phbm));
    DWORD dwBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);
    BITMAPINFO bmi;
    PVOID pBits;
    HRGN hrgn;
    DWORD dwError = 0;
    int i, n, Failed = 0;

    ok(phbm != NULL, "HeapAlloc failed\n");
    if (!phbm)
        return;
    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = 1;
    bmi.bmiHeader.biHeight = 1;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    for (n = 0; n < MAX_DIBS; n++)
    {
        SetLastError(0xdeadbeef);
        phbm[n] = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, &pBits, NULL, 0);
        if (!phbm[n])
        {
            dwError = GetLastError();
            break;
        }
    }
    ok(n < MAX_DIBS, "there is no limit\n");
    ok(dwError == ERROR_INVALID_PARAMETER, "after %d DIB sections the error is %lu\n", n, dwError);
    hrgn = CreateRectRgn(0, 0, 1, 1);
    ok(hrgn == NULL, "after %d DIB sections there was room for one more object\n", n);
    if (hrgn)
        DeleteObject(hrgn);
    for (i = 0; i < n; i++)
    {
        if (!DeleteObject(phbm[i]))
            Failed++;
    }
    ok(Failed == 0, "%d of %d were not deleted\n", Failed, n);
    ok(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) == dwBefore, "%lu GDI objects, %lu before\n",
       GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS), dwBefore);
    HeapFree(GetProcessHeap(), 0, phbm);
}

/* A child that makes DIB sections, draws into them and ends with all of them alive */
static
int
Child(void)
{
    HDC hdc = GetDC(NULL), hdcMem = CreateCompatibleDC(hdc);
    PDWORD pBits;
    HBITMAP hbm;
    int i, Made = 0;

    for (i = 0; i < 100; i++)
    {
        hbm = MakeDib(hdc, NULL, 0, &pBits);
        if (hbm && pBits)
        {
            HGDIOBJ hOld = SelectObject(hdcMem, hbm);
            PatBlt(hdcMem, 0, 0, DIB_CX, DIB_CY, WHITENESS);
            SelectObject(hdcMem, hOld);
            pBits[i] = i;
            Made++;
        }
    }

    /* and with DIB sections on a section of the paging file */
    {
        HANDLE hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 0x40000, NULL);

        for (i = 0; hMap && (i < 10); i++)
        {
            hbm = MakeDib(hdc, hMap, i * 0x4000, &pBits);
            if (hbm && pBits)
            {
                HGDIOBJ hOld = SelectObject(hdcMem, hbm);
                PatBlt(hdcMem, 0, 0, DIB_CX, DIB_CY, WHITENESS);
                SelectObject(hdcMem, hOld);
                Made++;
            }
        }
    }

    /* no DeleteObject: the process ends with the bitmaps and their bits */
    return (Made == 110) ? 0 : 1;
}

START_TEST(DIBSectionLifetime)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);
    HDC hdc, hdcMem;
    HBITMAP hbm;
    PDWORD pBits;
    HANDLE hMap;
    int i;

    if (argc >= 3 && !strcmp(argv[2], "child"))
        ExitProcess(Child());

    hdc = GetDC(NULL);
    hdcMem = CreateCompatibleDC(hdc);

    /* Without a section */
    hbm = MakeDib(hdc, NULL, 0, &pBits);
    ok(hbm != NULL && pBits != NULL, "CreateDIBSection failed\n");
    if (hbm && pBits)
    {
        DrawAndRead(hdcMem, hbm, pBits, "no section");
        GetSetDIBits(hdc, hbm, pBits);
        ok(DeleteObject(hbm), "DeleteObject failed\n");
    }

    /* On a section of the paging file, at an offset */
    hMap = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 0x20000, NULL);
    ok(hMap != NULL, "CreateFileMapping failed with %lu\n", GetLastError());
    if (hMap)
    {
        hbm = MakeDib(hdc, hMap, 0x1000, &pBits);
        ok(hbm != NULL && pBits != NULL, "CreateDIBSection on a section failed\n");
        if (hbm && pBits)
        {
            DrawAndRead(hdcMem, hbm, pBits, "section");
            GetSetDIBits(hdc, hbm, pBits);
            ok(DeleteObject(hbm), "DeleteObject failed\n");
        }
        CloseHandle(hMap);
    }

    /* Section views next to the program's own view */
    SectionViews(hdcMem, FALSE, 0x1000);
    SectionViews(hdcMem, TRUE, 0x1000);
    SectionViews(hdcMem, FALSE, 0x10040);

    BlitBetween(hdc);

    /* Many made and deleted: nothing stays behind */
    for (i = 0; i < 500; i++)
    {
        hbm = MakeDib(hdc, NULL, 0, &pBits);
        if (!hbm || !pBits)
            break;
        pBits[0] = i;
        DeleteObject(hbm);
    }
    ok(i == 500, "only %d of 500 DIB sections were made\n", i);

    hbm = MakeDib(hdc, NULL, 0, &pBits);
    ok(hbm != NULL && pBits != NULL, "CreateDIBSection failed\n");
    if (hbm && pBits)
    {
        ResetAndUndo(pBits, DIB_CX * DIB_CY * sizeof(DWORD), "bits");
        ok(DeleteObject(hbm), "DeleteObject failed\n");
    }
    pBits = VirtualAlloc(NULL, 0x2000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(pBits != NULL, "VirtualAlloc failed\n");
    if (pBits)
    {
        ResetAndUndo(pBits, 0x2000, "memory");
        VirtualFree(pBits, 0, MEM_RELEASE);
    }

    UntilTheLimit();

    /* A process that ends with live DIB sections */
    {
        char Cmd[MAX_PATH + 64], Self[MAX_PATH];
        STARTUPINFOA si = { sizeof(si) };
        PROCESS_INFORMATION pi = { 0 };
        DWORD Code = 0xFFFF;

        GetModuleFileNameA(NULL, Self, sizeof(Self));
        sprintf(Cmd, "\"%s\" DIBSectionLifetime child", Self);
        ok(CreateProcessA(NULL, Cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi), "CreateProcess failed\n");
        if (pi.hProcess)
        {
            ok(WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0, "the child did not end\n");
            GetExitCodeProcess(pi.hProcess, &Code);
            ok(Code == 0, "the child ended with %lu\n", Code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }

    DeleteDC(hdcMem);
    ReleaseDC(NULL, hdc);
}
