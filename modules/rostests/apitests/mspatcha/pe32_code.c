/*
 * PROJECT:     mspatcha_apitest
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for the header of a patch and for patches that Windows refuses
 * COPYRIGHT:   Copyright 2026 the NitroOS project
 *
 * A header that turns the rebase off (0x40000) must turn the fix of the resource time off (0x400000) too:
 * ApplyPatchToFileW of Windows refuses the patch with ERROR_PATCH_CORRUPT otherwise, and when both are off,
 * the patch is accepted at the header and refused at the end if the new file is not what the rules give.
 * The vectors were made by the project, see the header file of the vectors. No file is written by a refused patch.
 */

#define WIN32_NO_STATUS
#include <windows.h>

#include "wine/test.h"
#include <patchapi.h>

#include "pe32_code_vectors.h"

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

static void test_reject(const char *label, const BYTE *old, DWORD old_size, const BYTE *patch, DWORD patch_size,
    DWORD expected_error)
{
    char dir[MAX_PATH], old_name[MAX_PATH], patch_name[MAX_PATH], new_name[MAX_PATH];
    BOOL ret;

    GetTempPathA(sizeof(dir), dir);
    strcpy(old_name, dir);
    strcat(old_name, "mpc_old.bin");
    strcpy(patch_name, dir);
    strcat(patch_name, "mpc_patch.bin");
    strcpy(new_name, dir);
    strcat(new_name, "mpc_new.bin");
    DeleteFileA(new_name);

    ok(write_file(old_name, old, old_size), "%s: cannot write the old file\n", label);
    ok(write_file(patch_name, patch, patch_size), "%s: cannot write the patch\n", label);

    SetLastError(0xdeadbeef);
    ret = ApplyPatchToFileA(patch_name, old_name, new_name, 0);
    ok(!ret, "%s: ApplyPatchToFileA succeeded\n", label);
    ok(GetLastError() == expected_error, "%s: error is 0x%08lx, expected 0x%08lx\n", label, GetLastError(),
        expected_error);
    ok(GetFileAttributesA(new_name) == INVALID_FILE_ATTRIBUTES, "%s: a new file was written\n", label);

    DeleteFileA(new_name);
    DeleteFileA(patch_name);
    DeleteFileA(old_name);
}

START_TEST(pe32_code)
{
    test_reject("rebase_off_a", rules_old, sizeof(rules_old), rules_pa, sizeof(rules_pa), ERROR_PATCH_CORRUPT);
    test_reject("rebase_off_b", reloc_old, sizeof(reloc_old), reloc_pa, sizeof(reloc_pa), ERROR_PATCH_CORRUPT);
    test_reject("both_off_a", rules_old, sizeof(rules_old), rules_T_pa, sizeof(rules_T_pa), ERROR_PATCH_WRONG_FILE);
    test_reject("both_off_b", reloc_old, sizeof(reloc_old), reloc_T_pa, sizeof(reloc_T_pa), ERROR_PATCH_WRONG_FILE);
}
