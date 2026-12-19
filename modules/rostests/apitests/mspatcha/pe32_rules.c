/*
 * PROJECT:     mspatcha_apitest
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for single rules of the transform of a 32-bit file in a patch, with patches that were checked on Windows
 * COPYRIGHT:   Copyright 2026 the NitroOS project
 *
 * Each row is a small patch of a synthetic old file whose new file is a few bytes of the old file after the
 * transform of the patch tool: ApplyPatchToFileW accepts the patch only if its transform does what the row says.
 * See the header file of the vectors for what each row checks and how it was made. The rows were run on
 * ApplyPatchToFileW of Windows 10 (19045). A refused row fails with the error of the table and leaves no new file.
 */

#define WIN32_NO_STATUS
#include <windows.h>

#include "wine/test.h"
#include <patchapi.h>

#include "pe32_rules_vectors.h"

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

static DWORD crc32_of(const BYTE *data, DWORD size)
{
    DWORD crc = 0xffffffff, i;
    int bit;

    for (i = 0; i < size; ++i)
    {
        crc ^= data[i];
        for (bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
    }
    return ~crc;
}

static BOOL file_crc(const char *name, DWORD *size, DWORD *crc)
{
    BYTE buffer[256];
    DWORD read;
    HANDLE file = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    BOOL ret = FALSE;

    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    *size = GetFileSize(file, NULL);
    if (*size <= sizeof(buffer) && ReadFile(file, buffer, *size, &read, NULL) && read == *size)
    {
        *crc = crc32_of(buffer, *size);
        ret = TRUE;
    }
    CloseHandle(file);
    return ret;
}

static void test_row(const struct row *row)
{
    char dir[MAX_PATH], old_name[MAX_PATH], patch_name[MAX_PATH], new_name[MAX_PATH];
    DWORD size, crc;
    BOOL ret;

    GetTempPathA(sizeof(dir), dir);
    strcpy(old_name, dir);
    strcat(old_name, "mpr_old.bin");
    strcpy(patch_name, dir);
    strcat(patch_name, "mpr_patch.bin");
    strcpy(new_name, dir);
    strcat(new_name, "mpr_new.bin");
    DeleteFileA(new_name);

    ok(write_file(old_name, row->old, row->old_size), "%s: cannot write the old file\n", row->name);
    ok(write_file(patch_name, row->patch, row->patch_size), "%s: cannot write the patch\n", row->name);

    SetLastError(0xdeadbeef);
    ret = ApplyPatchToFileA(patch_name, old_name, new_name, 0);
    if (!row->error)
    {
        ok(ret, "%s: ApplyPatchToFileA failed, error 0x%08lx\n", row->name, GetLastError());
        ok(file_crc(new_name, &size, &crc), "%s: no new file\n", row->name);
        ok(size == row->new_size && crc == row->new_crc, "%s: the new file is not the expected one: %lu bytes, CRC 0x%08lx\n",
            row->name, size, crc);
    }
    else
    {
        ok(!ret, "%s: ApplyPatchToFileA succeeded\n", row->name);
        ok(GetLastError() == row->error, "%s: error is 0x%08lx, expected 0x%08lx\n", row->name, GetLastError(), row->error);
        ok(GetFileAttributesA(new_name) == INVALID_FILE_ATTRIBUTES, "%s: a new file was written\n", row->name);
    }

    DeleteFileA(new_name);
    DeleteFileA(patch_name);
    DeleteFileA(old_name);
}

START_TEST(pe32_rules)
{
    unsigned i;

    for (i = 0; i < ARRAY_SIZE(rows); ++i)
        test_row(&rows[i]);
}
