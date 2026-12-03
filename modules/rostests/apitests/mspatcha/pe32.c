/*
 * PROJECT:     mspatcha_apitest
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for the patches of 32-bit executables: normalization of the old file and rift table
 * COPYRIGHT:   Copyright 2026 the NitroOS project
 *
 * The expected results were measured with ApplyPatchToFileW of Windows Server 2022 on the same files:
 * the patch applies to the old file and to the old file rebased to another image base (with the
 * checksum of the rebased file), and does not apply (ERROR_PATCH_WRONG_FILE, no output file) to the
 * old file with a changed code byte or to a file of other data; applied to the new file it succeeds
 * and the output is that file.
 */

#define WIN32_NO_STATUS
#include <windows.h>

#include "wine/test.h"
#include <patchapi.h>

#include "pe32_vectors.h"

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

static BOOL file_equals(const char *name, const void *data, DWORD size)
{
    BYTE buffer[8192];
    DWORD read;
    HANDLE file = CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    BOOL ret = FALSE;

    if (file == INVALID_HANDLE_VALUE)
        return FALSE;
    if (GetFileSize(file, NULL) == size && size <= sizeof(buffer)
        && ReadFile(file, buffer, size, &read, NULL) && read == size)
        ret = !memcmp(buffer, data, size);
    CloseHandle(file);
    return ret;
}

static void test_apply(const char *label, const BYTE *old, DWORD old_size, BOOL expect_success, BOOL check_test_only)
{
    char dir[MAX_PATH], old_name[MAX_PATH], patch_name[MAX_PATH], new_name[MAX_PATH];
    BOOL ret;

    GetTempPathA(sizeof(dir), dir);
    strcpy(old_name, dir);
    strcat(old_name, "mpa_old.bin");
    strcpy(patch_name, dir);
    strcat(patch_name, "mpa_patch.bin");
    strcpy(new_name, dir);
    strcat(new_name, "mpa_new.bin");
    DeleteFileA(new_name);

    ok(write_file(old_name, old, old_size), "%s: cannot write the old file\n", label);
    ok(write_file(patch_name, m1_m2_pa, sizeof(m1_m2_pa)), "%s: cannot write the patch\n", label);

    SetLastError(0xdeadbeef);
    ret = ApplyPatchToFileA(patch_name, old_name, new_name, 0);
    if (expect_success)
    {
        ok(ret, "%s: ApplyPatchToFileA failed, error 0x%08lx\n", label, GetLastError());
        ok(file_equals(new_name, m2_dll, sizeof(m2_dll)), "%s: the new file is not the expected one\n", label);

        if (check_test_only)
        {
            SetLastError(0xdeadbeef);
            ret = TestApplyPatchToFileA(patch_name, old_name, 0);
            ok(ret, "%s: TestApplyPatchToFileA failed, error 0x%08lx\n", label, GetLastError());
        }
    }
    else
    {
        ok(!ret, "%s: ApplyPatchToFileA succeeded\n", label);
        ok(GetLastError() == ERROR_PATCH_WRONG_FILE, "%s: error is 0x%08lx\n", label, GetLastError());
        ok(GetFileAttributesA(new_name) == INVALID_FILE_ATTRIBUTES, "%s: the new file exists\n", label);
    }

    DeleteFileA(new_name);
    DeleteFileA(patch_name);
    DeleteFileA(old_name);
}

START_TEST(pe32)
{
    BYTE bad[sizeof(m1_dll)];

    /* the old file as it was linked */
    test_apply("old", m1_dll, sizeof(m1_dll), TRUE, TRUE);

    /* the same file rebased to another image base, with its checksum recomputed */
    test_apply("rebased", m1_rebased_dll, sizeof(m1_rebased_dll), TRUE, TRUE);

    /* the new file itself: nothing to do, the output is the same file */
    test_apply("new", m2_dll, sizeof(m2_dll), TRUE, FALSE);

    /* one code byte changed: not the old file of the patch */
    memcpy(bad, m1_dll, sizeof(bad));
    bad[0x400 + 0x20] ^= 1;
    test_apply("changed", bad, sizeof(bad), FALSE, FALSE);

    /* the file is not a 32-bit executable at all: its CRC does not match either */
    memset(bad, 0x5a, sizeof(bad));
    test_apply("garbage", bad, sizeof(bad), FALSE, FALSE);
}
