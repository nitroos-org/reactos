/*
 * PROJECT:     ReactOS API Tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Metafiles on the clipboard are read by another process: an enhanced metafile and a metafile picture
 *              put there by one process come out intact in a child process. A server metafile that was made but
 *              never put on the clipboard belongs to the process that made it: other processes cannot read it, and
 *              it is gone when that process ends.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

HANDLE WINAPI GdiConvertEnhMetaFile(HANDLE);
HANDLE WINAPI GdiCreateLocalEnhMetaFile(HANDLE);

#define EMF_RECTS 7

static HENHMETAFILE
MakeEmf(void)
{
    HDC hdc = CreateEnhMetaFileW(NULL, NULL, NULL, NULL);
    int i;

    for (i = 0; i < EMF_RECTS; i++)
        Rectangle(hdc, i, i, 100 + i, 100 + i);
    return CloseEnhMetaFile(hdc);
}

static HGLOBAL
MakeMetaFilePict(void)
{
    HDC hdc = CreateMetaFileW(NULL);
    HMETAFILE hmf;
    HGLOBAL hGlobal;
    METAFILEPICT *pInfo;

    Rectangle(hdc, 0, 0, 100, 100);
    hmf = CloseMetaFile(hdc);
    hGlobal = GlobalAlloc(GMEM_MOVEABLE, sizeof(*pInfo));
    pInfo = GlobalLock(hGlobal);
    pInfo->mm = MM_ANISOTROPIC;
    pInfo->xExt = 1234;
    pInfo->yExt = 4321;
    pInfo->hMF = hmf;
    GlobalUnlock(hGlobal);
    return hGlobal;
}

/* The reader: what the parent put on the clipboard is there and intact. Returns the number of problems. */
static int
ReaderProcess(void)
{
    int bad = 0;
    HENHMETAFILE hemf;
    HGLOBAL hPict;
    METAFILEPICT *pInfo;
    ENHMETAHEADER emh;
    UINT cb;

    if (!OpenClipboard(NULL))
        return 100;

    if (!IsClipboardFormatAvailable(CF_ENHMETAFILE) || !IsClipboardFormatAvailable(CF_METAFILEPICT))
        bad += 1;

    hemf = GetClipboardData(CF_ENHMETAFILE);
    if (!hemf)
        bad += 2;
    else
    {
        cb = GetEnhMetaFileHeader(hemf, sizeof(emh), &emh);
        if (cb != sizeof(emh) || emh.iType != EMR_HEADER || emh.dSignature != ENHMETA_SIGNATURE)
            bad += 4;
        if (GetEnhMetaFileBits(hemf, 0, NULL) < sizeof(emh))
            bad += 8;
    }

    hPict = GetClipboardData(CF_METAFILEPICT);
    if (!hPict)
        bad += 16;
    else
    {
        pInfo = GlobalLock(hPict);
        if (!pInfo || pInfo->mm != MM_ANISOTROPIC || pInfo->xExt != 1234 || pInfo->yExt != 4321 || !pInfo->hMF)
            bad += 32;
        else if (GetMetaFileBitsEx(pInfo->hMF, 0, NULL) == 0)
            bad += 64;
        if (pInfo)
            GlobalUnlock(hPict);
    }

    CloseClipboard();
    return bad;
}

/* The maker: a server metafile that never goes to the clipboard; its handle goes to a file; then it waits */
static int
MakerProcess(const char *pszFile)
{
    HENHMETAFILE hemf = MakeEmf();
    HANDLE hmo = GdiConvertEnhMetaFile(hemf);
    char Temp[MAX_PATH + 8];
    HANDLE hFile;
    char Text[40];
    DWORD cb;

    if (!hmo)
        return 100;

    /* Written under another name and renamed, so the parent sees it whole */
    sprintf(Temp, "%s.tmp", pszFile);
    hFile = CreateFileA(Temp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return 101;
    sprintf(Text, "%lu", (unsigned long)(ULONG_PTR)hmo);
    WriteFile(hFile, Text, (DWORD)strlen(Text), &cb, NULL);
    CloseHandle(hFile);
    MoveFileA(Temp, pszFile);

    Sleep(60000);
    return 0;
}

static BOOL
StartChild(const char *pszArgs, PROCESS_INFORMATION *pPi)
{
    STARTUPINFOA Si = { sizeof(Si) };
    char Path[MAX_PATH], CmdLine[2 * MAX_PATH];

    GetModuleFileNameA(NULL, Path, sizeof(Path));
    sprintf(CmdLine, "\"%s\" ClipboardMetafileCrossProcess %s", Path, pszArgs);
    return CreateProcessA(NULL, CmdLine, NULL, NULL, FALSE, 0, NULL, NULL, &Si, pPi);
}

static void
test_CrossProcessRead(void)
{
    HENHMETAFILE hemf = MakeEmf();
    HGLOBAL hPict = MakeMetaFilePict();
    PROCESS_INFORMATION Pi;
    DWORD ExitCode = 0xFFFF;

    ok(OpenClipboard(NULL), "OpenClipboard failed %lu\n", GetLastError());
    EmptyClipboard();
    ok(SetClipboardData(CF_ENHMETAFILE, hemf) != NULL, "SetClipboardData(CF_ENHMETAFILE) failed %lu\n", GetLastError());
    ok(SetClipboardData(CF_METAFILEPICT, hPict) != NULL, "SetClipboardData(CF_METAFILEPICT) failed %lu\n", GetLastError());
    CloseClipboard();

    if (!StartChild("reader", &Pi))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }
    ok(WaitForSingleObject(Pi.hProcess, 30000) == WAIT_OBJECT_0, "the reader did not end\n");
    GetExitCodeProcess(Pi.hProcess, &ExitCode);
    ok(ExitCode == 0, "the reader process found problems: 0x%lx\n", ExitCode);
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);

    ok(OpenClipboard(NULL), "OpenClipboard failed %lu\n", GetLastError());
    EmptyClipboard();
    CloseClipboard();
}

static void
test_NotOnClipboard(void)
{
    char Path[MAX_PATH], FileName[MAX_PATH + 8];
    PROCESS_INFORMATION Pi;
    HANDLE hFile, hmo, hRead;
    char Text[40] = { 0 };
    DWORD cb, i;

    GetTempPathA(sizeof(Path), Path);
    sprintf(FileName, "%scbmeta%lu.txt", Path, GetCurrentProcessId());
    DeleteFileA(FileName);

    sprintf(Path, "maker %s", FileName);
    if (!StartChild(Path, &Pi))
    {
        skip("CreateProcess failed with %lu\n", GetLastError());
        return;
    }

    for (i = 0; i < 100; i++)
    {
        if (GetFileAttributesA(FileName) != INVALID_FILE_ATTRIBUTES)
            break;
        Sleep(100);
    }
    hFile = CreateFileA(FileName, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "the maker did not write the handle\n");
    if (hFile == INVALID_HANDLE_VALUE)
    {
        TerminateProcess(Pi.hProcess, 0);
        goto done;
    }
    ReadFile(hFile, Text, sizeof(Text) - 1, &cb, NULL);
    CloseHandle(hFile);
    hmo = (HANDLE)(ULONG_PTR)strtoul(Text, NULL, 10);

    /* Another process does not get at it while its maker lives */
    hRead = GdiCreateLocalEnhMetaFile(hmo);
    ok(hRead == NULL, "another process read a server metafile that was not on the clipboard\n");
    if (hRead)
        DeleteEnhMetaFile(hRead);

    /* and it is gone with its maker */
    TerminateProcess(Pi.hProcess, 0);
    WaitForSingleObject(Pi.hProcess, 10000);
    Sleep(300);
    hRead = GdiCreateLocalEnhMetaFile(hmo);
    ok(hRead == NULL, "a server metafile outlived its maker\n");
    if (hRead)
        DeleteEnhMetaFile(hRead);

done:
    CloseHandle(Pi.hProcess);
    CloseHandle(Pi.hThread);
    DeleteFileA(FileName);
}

START_TEST(ClipboardMetafileCrossProcess)
{
    char **argv;
    int argc = winetest_get_mainargs(&argv);

    if (argc >= 3 && !strcmp(argv[2], "reader"))
        ExitProcess(ReaderProcess());
    if (argc >= 4 && !strcmp(argv[2], "maker"))
        ExitProcess(MakerProcess(argv[3]));

    test_CrossProcessRead();
    test_NotOnClipboard();
}
