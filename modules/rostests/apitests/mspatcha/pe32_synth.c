/*
 * PROJECT:     mspatcha_apitest
 * LICENSE:     GPL-2.0+ (https://spdx.org/licenses/GPL-2.0+)
 * PURPOSE:     Tests for the jumps that the patch tool moves in a 32-bit file, with patches that Windows made
 * COPYRIGHT:   Copyright 2026 the NitroOS project
 *
 * Each old file has one call or jump whose target is in the first section of code while the second section of
 * code moves in the new file. The patches were made by CreatePatchFileW of Windows, so they apply only if the
 * jump is moved (or left) as the tool of Windows does it:
 *  - an E9 jump to a function is moved;
 *  - an E9 jump to a byte of a relocated field is left as it is;
 *  - 83 E9 xx xx xx xx (sub ecx,imm8) is moved as a jump of five bytes that starts at the ModRM byte E9;
 *  - the same jump to a relocated field is left as it is;
 *  - 0F B7 0F 8B xx xx xx xx (movzx ecx,word [edi]; ...) is moved as the jump 0F 8B that starts at the ModRM byte 0F.
 * The patches with a certificate table entry are described in their header file.
 * The rejected patches fail with ERROR_PATCH_WRONG_FILE and leave no new file.
 */

#define WIN32_NO_STATUS
#include <windows.h>

#include "wine/test.h"
#include <patchapi.h>

#include "pe32_synth_vectors.h"
#include "pe32_cert_vectors.h"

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

/* The size and the CRC32 of a file, or FALSE if it does not exist or is longer than 64 KB */
static BOOL file_crc(const char *name, DWORD *size, DWORD *crc)
{
    static BYTE buffer[0x10000];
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

static void test_vector(const char *label, const BYTE *old, DWORD old_size, const BYTE *patch, DWORD patch_size,
    DWORD new_size, DWORD new_crc, DWORD expected_error)
{
    char dir[MAX_PATH], old_name[MAX_PATH], patch_name[MAX_PATH], new_name[MAX_PATH];
    DWORD size, crc;
    BOOL ret;

    GetTempPathA(sizeof(dir), dir);
    strcpy(old_name, dir);
    strcat(old_name, "mps_old.bin");
    strcpy(patch_name, dir);
    strcat(patch_name, "mps_patch.bin");
    strcpy(new_name, dir);
    strcat(new_name, "mps_new.bin");
    DeleteFileA(new_name);

    ok(write_file(old_name, old, old_size), "%s: cannot write the old file\n", label);
    ok(write_file(patch_name, patch, patch_size), "%s: cannot write the patch\n", label);

    SetLastError(0xdeadbeef);
    ret = ApplyPatchToFileA(patch_name, old_name, new_name, 0);
    if (!expected_error)
    {
        ok(ret, "%s: ApplyPatchToFileA failed, error 0x%08lx\n", label, GetLastError());
        ok(file_crc(new_name, &size, &crc), "%s: no new file\n", label);
        ok(size == new_size && crc == new_crc, "%s: the new file is not the expected one: %lu bytes, CRC 0x%08lx\n",
            label, size, crc);
    }
    else
    {
        ok(!ret, "%s: ApplyPatchToFileA succeeded\n", label);
        ok(GetLastError() == expected_error, "%s: error is 0x%08lx, expected 0x%08lx\n", label, GetLastError(),
            expected_error);
        ok(GetFileAttributesA(new_name) == INVALID_FILE_ATTRIBUTES, "%s: a new file was written\n", label);
    }

    DeleteFileA(new_name);
    DeleteFileA(patch_name);
    DeleteFileA(old_name);
}

#define ACCEPT(n) test_vector(#n, n##_old, sizeof(n##_old), n##_pa, sizeof(n##_pa), n##_new_size, n##_new_crc, 0)
#define ACCEPT_ON(n, old) test_vector(#n, old##_old, sizeof(old##_old), n##_pa, sizeof(n##_pa), 5, n##_new_crc, 0)
#define REJECT_ON(n, old) test_vector(#n, old##_old, sizeof(old##_old), n##_pa, sizeof(n##_pa), 5, n##_new_crc, \
    ERROR_PATCH_WRONG_FILE)
#define REJECT(n, old, e) test_vector(#n, old##_old, sizeof(old##_old), n##_pa, sizeof(n##_pa), 0, 0, e)

START_TEST(pe32_synth)
{
    ACCEPT(jump_moves);
    ACCEPT(jump_reloc_target);
    ACCEPT(modrm_e9);
    ACCEPT(modrm_reloc_target);
    ACCEPT(jcc_8b);

    REJECT(rej_jump_moves, jump_moves, ERROR_PATCH_WRONG_FILE);
    REJECT(rej_jump_reloc_target, jump_reloc_target, ERROR_PATCH_WRONG_FILE);
    REJECT(rej_modrm_reloc_target, modrm_reloc_target, ERROR_PATCH_WRONG_FILE);

    /* a call or a jump is left as it is when its first byte or its target is in the range of the certificate table */
    ACCEPT_ON(u_cert_site, cert_site);
    ACCEPT_ON(u_cert_target, cert_target);
    ACCEPT_ON(m_cert_small, cert_small);
    REJECT_ON(m_cert_site, cert_site);
    REJECT_ON(m_cert_target, cert_target);
    REJECT_ON(u_cert_small, cert_small);
}
