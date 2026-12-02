/*
 * PROJECT:     mspatcha_apitest
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Test of a patch whose old file is larger than the window of the compression
 * COPYRIGHT:   Copyright 2026 the NitroOS project
 *
 * The old file is 9 MB of generated data, the window of PATCH_OPTION_USE_LZX_A is 8 MB. The patch was made by
 * CreatePatchFileW of Windows Server 2022 and applied there (the output is the new file): only the first 8 MB of
 * the old file are reference data of the stream, the new file starts after them.
 */

#define WIN32_NO_STATUS
#include <windows.h>

#include "wine/test.h"
#include <patchapi.h>

#include "window_vectors.h"

#define OLD_SIZE (9 << 20)
#define BLOCK 8192

static void generate(BYTE *buffer, DWORD size, DWORD seed)
{
    DWORD i;

    for (i = 0; i < size; ++i)
    {
        seed = seed * 1664525 + 1013904223;
        buffer[i] = seed >> 24;
    }
}

static BOOL write_file(const char *name, const void *data, DWORD size)
{
    DWORD written;
    HANDLE file = CreateFileA(name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    BOOL ret;

    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    ret = WriteFile(file, data, size, &written, NULL) && written == size;
    CloseHandle(file);
    return ret;
}

START_TEST(window)
{
    static const DWORD offsets[] = { 0x00123456, 0x00456789, 0x0010abcd, 0x006fe000, OLD_SIZE - 0x10000,
        0x0003c001, 0x005a5a5a, 0x00200000, 0x00000100 };
    char dir[MAX_PATH], old_name[MAX_PATH], patch_name[MAX_PATH], new_name[MAX_PATH];
    BYTE *old, *expected, *actual;
    DWORD size, read, i;
    HANDLE file;
    BOOL ret;

    old = HeapAlloc(GetProcessHeap(), 0, OLD_SIZE);
    expected = HeapAlloc(GetProcessHeap(), 0, ARRAY_SIZE(offsets) * BLOCK);
    actual = HeapAlloc(GetProcessHeap(), 0, ARRAY_SIZE(offsets) * BLOCK + 1);
    if (!old || !expected || !actual)
    {
        skip("out of memory\n");
        return;
    }
    generate(old, OLD_SIZE, 12345);
    for (i = 0; i < ARRAY_SIZE(offsets); ++i)
        memcpy(expected + i * BLOCK, old + offsets[i], BLOCK);

    GetTempPathA(sizeof(dir), dir);
    strcpy(old_name, dir);
    strcat(old_name, "mpa_wold.bin");
    strcpy(patch_name, dir);
    strcat(patch_name, "mpa_wpatch.bin");
    strcpy(new_name, dir);
    strcat(new_name, "mpa_wnew.bin");
    ret = write_file(old_name, old, OLD_SIZE) && write_file(patch_name, window_patch, sizeof(window_patch));
    ok(ret, "cannot write the files, error %lu\n", GetLastError());
    DeleteFileA(new_name);

    SetLastError(0xdeadbeef);
    ret = ApplyPatchToFileA(patch_name, old_name, new_name, 0);
    ok(ret, "ApplyPatchToFile failed, error %lu\n", GetLastError());
    if (ret)
    {
        file = CreateFileA(new_name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
        ok(file != INVALID_HANDLE_VALUE, "cannot open the new file, error %lu\n", GetLastError());
        if (file != INVALID_HANDLE_VALUE)
        {
            size = GetFileSize(file, NULL);
            ok(size == ARRAY_SIZE(offsets) * BLOCK, "wrong size %lu\n", size);
            ret = ReadFile(file, actual, ARRAY_SIZE(offsets) * BLOCK + 1, &read, NULL);
            ok(ret && read == ARRAY_SIZE(offsets) * BLOCK && !memcmp(actual, expected, read),
                "wrong data (read %lu)\n", read);
            CloseHandle(file);
        }
    }

    DeleteFileA(old_name);
    DeleteFileA(patch_name);
    DeleteFileA(new_name);
    HeapFree(GetProcessHeap(), 0, old);
    HeapFree(GetProcessHeap(), 0, expected);
    HeapFree(GetProcessHeap(), 0, actual);
}
