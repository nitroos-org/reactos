/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test AddFontResourceEx when the bookkeeping of the font file's mapping cannot be allocated
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Debug builds of win32k cannot allocate the structure that keeps the mapping of a font file whose name ends in
 * GdiDbgFailFontMem.ttf, as when the paged pool is short. Adding a private copy of arial.ttf under such a name must
 * fail, every time, and leave the file free (it can be deleted: the mapping and the handle are gone); the same font
 * under another name must be added and removed. Before the fix the font was read through the NULL structure (a
 * kernel stop). Without the hook (Release builds) the font is added and the rows are skipped.
 */

#include "precomp.h"

#define ROUNDS 5

START_TEST(FontFileMemFailure)
{
    WCHAR Src[MAX_PATH], FailPath[MAX_PATH], OkPath[MAX_PATH], TempDir[MAX_PATH];
    ULONG i, Failed = 0;
    INT Ret;

    GetWindowsDirectoryW(Src, MAX_PATH);
    wcscat(Src, L"\\Fonts\\arial.ttf");
    if (GetFileAttributesW(Src) == INVALID_FILE_ATTRIBUTES)
    {
        skip("arial.ttf not installed\n");
        return;
    }
    GetTempPathW(MAX_PATH, TempDir);
    _snwprintf(FailPath, MAX_PATH, L"%ls%lu-GdiDbgFailFontMem.ttf", TempDir, GetCurrentProcessId());
    _snwprintf(OkPath, MAX_PATH, L"%ls%lu-FontMemOk.ttf", TempDir, GetCurrentProcessId());
    ok(CopyFileW(Src, FailPath, FALSE), "CopyFileW failed: %lu\n", GetLastError());
    ok(CopyFileW(Src, OkPath, FALSE), "CopyFileW failed: %lu\n", GetLastError());

    for (i = 0; i < ROUNDS; i++)
    {
        Ret = AddFontResourceExW(FailPath, FR_PRIVATE, 0);
        if (Ret > 0)
        {
            RemoveFontResourceExW(FailPath, FR_PRIVATE, 0);
            if (i == 0)
            {
                skip("The font was added (no failure injection in this build)\n");
                goto Cleanup;
            }
            ok(0, "row %lu: the font was added\n", i);
            continue;
        }
        Failed++;
    }
    ok(Failed == ROUNDS, "%lu of %u additions failed\n", Failed, ROUNDS);

    /* Another name works */
    Ret = AddFontResourceExW(OkPath, FR_PRIVATE, 0);
    ok(Ret > 0, "AddFontResourceExW failed: %d\n", Ret);
    if (Ret > 0)
        ok(RemoveFontResourceExW(OkPath, FR_PRIVATE, 0), "RemoveFontResourceExW failed: %lu\n", GetLastError());

Cleanup:
    /* The file of a failed load is not held */
    ok(DeleteFileW(FailPath), "DeleteFileW failed: %lu\n", GetLastError());
    ok(DeleteFileW(OkPath), "DeleteFileW failed: %lu\n", GetLastError());
}
