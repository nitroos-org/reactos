/*
 * PROJECT:     mspatcha_apitest
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for the walk of the code and the relocation table of a 32-bit file in a patch
 * COPYRIGHT:   Copyright 2026 the NitroOS project
 *
 * The rules that these files show were found by comparing the output of ApplyPatchToFileW of Windows
 * with the data the decoder needs to make it; the files themselves are made by the project (see the
 * vectors). Each patch applies only if the walk does what the rules say: a jump whose operand is a
 * relocated field, a jump ending at the end of the code section, a jump from the first bytes of a span
 * to the last bytes of the span before it, and a jump to a target below the first point of the table
 * are not moved; the conditional jump after a short jump 0xEB 0x0F is; the call is (the stream has no
 * E8 translation). The relocation table of the second patch is longer than the raw data of its section.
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

static BOOL file_equals(const char *name, const void *data, DWORD size)
{
    BYTE buffer[4096];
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

static void test_vector(const char *label, const BYTE *old, DWORD old_size, const BYTE *patch, DWORD patch_size,
    const BYTE *new, DWORD new_size)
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
    ok(ret, "%s: ApplyPatchToFileA failed, error 0x%08lx\n", label, GetLastError());
    ok(file_equals(new_name, new, new_size), "%s: the new file is not the expected one\n", label);

    DeleteFileA(new_name);
    DeleteFileA(patch_name);
    DeleteFileA(old_name);
}

START_TEST(pe32_code)
{
    test_vector("jumps", rules_old, sizeof(rules_old), rules_pa, sizeof(rules_pa), rules_new, sizeof(rules_new));
    test_vector("relocations", reloc_old, sizeof(reloc_old), reloc_pa, sizeof(reloc_pa), reloc_new, sizeof(reloc_new));
}
