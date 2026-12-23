/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Many DIB sections at once, with bits of their own and on a section, deleted in a mixed order: each delete
 *              takes the bits of that bitmap and of no other
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#define DIB_COUNT 900       /* every third one on the section */
#define STRIDE 337          /* no common factor with DIB_COUNT */

static HBITMAP ahbm[DIB_COUNT];
static PDWORD apBits[DIB_COUNT];

static
BOOL
MakeDib(
    _In_ int i,
    _In_ HANDLE hSection)
{
    BITMAPINFO bmi;

    ZeroMemory(&bmi, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = 1 + i % 3 * 1024;   /* 1, 2 or 3 pages */
    bmi.bmiHeader.biHeight = 1;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    apBits[i] = NULL;
    ahbm[i] = CreateDIBSection(NULL, &bmi, DIB_RGB_COLORS, (PVOID *)&apBits[i], (i % 3 == 0) ? hSection : NULL, 0);
    return (ahbm[i] != NULL) && (apBits[i] != NULL);
}

/* Is the memory of every live bitmap still there, with what was written to it? Those on the section share their bits */
static
int
CountBad(void)
{
    MEMORY_BASIC_INFORMATION mbi;
    int i, Bad = 0;

    for (i = 0; i < DIB_COUNT; i++)
    {
        if (ahbm[i] == NULL)
            continue;
        if (!VirtualQuery(apBits[i], &mbi, sizeof(mbi)) || (mbi.State != MEM_COMMIT) || (mbi.Protect != PAGE_READWRITE))
            Bad++;
        else if (*apBits[i] != ((i % 3 == 0) ? 0x5EC : (DWORD)i))
            Bad++;
    }
    return Bad;
}

START_TEST(DIBSectionMany)
{
    HANDLE hSection;
    PDWORD pView, pOther;
    MEMORY_BASIC_INFORMATION mbi;
    int i, n, Made = 0, NotDeleted = 0, NotGone = 0, NotUnmapped = 0, Bad;
    DWORD dwBefore;

    hSection = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, 0x10000, NULL);
    ok(hSection != NULL, "CreateFileMapping failed with %lu\n", GetLastError());
    pView = MapViewOfFile(hSection, FILE_MAP_WRITE, 0, 0, 0);
    ok(pView != NULL, "MapViewOfFile failed with %lu\n", GetLastError());
    if (pView == NULL)
        return;
    dwBefore = GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS);

    for (i = 0; i < DIB_COUNT; i++)
    {
        if (MakeDib(i, hSection))
        {
            *apBits[i] = i;
            Made++;
        }
    }
    ok(Made == DIB_COUNT, "%d of %d DIB sections were made\n", Made, DIB_COUNT);
    *pView = 0x5EC;
    Bad = CountBad();
    ok(Bad == 0, "%d DIB sections have wrong bits\n", Bad);

    for (n = 0; n < DIB_COUNT; n++)
    {
        i = n * STRIDE % DIB_COUNT;
        if (ahbm[i] == NULL)
            continue;
        if (!DeleteObject(ahbm[i]))
            NotDeleted++;
        ahbm[i] = NULL;
        /* Nothing else in this thread takes addresses here */
        if (VirtualQuery(apBits[i], &mbi, sizeof(mbi)) && (mbi.State != MEM_FREE))
            NotGone++;

        /* A view of the program's own comes and goes between them */
        pOther = MapViewOfFile(hSection, FILE_MAP_READ, 0, 0, 0);
        if ((pOther == NULL) || (*pOther != 0x5EC) || !UnmapViewOfFile(pOther))
            NotUnmapped++;

        if (n % 100 == 0)
        {
            Bad = CountBad();
            ok(Bad == 0, "after %d deletes %d DIB sections have wrong bits\n", n + 1, Bad);
        }
    }
    ok(NotDeleted == 0, "%d DIB sections were not deleted\n", NotDeleted);
    ok(NotGone == 0, "the bits of %d DIB sections stayed after DeleteObject\n", NotGone);
    ok(NotUnmapped == 0, "%d views of the program failed\n", NotUnmapped);
    ok(GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS) == dwBefore, "%lu GDI objects, %lu before\n",
       GetGuiResources(GetCurrentProcess(), GR_GDIOBJECTS), dwBefore);

    ok(*pView == 0x5EC, "the program's own view holds %lx\n", *pView);
    ok(UnmapViewOfFile(pView), "UnmapViewOfFile failed with %lu\n", GetLastError());
    CloseHandle(hSection);
}
