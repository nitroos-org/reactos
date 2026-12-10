/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.0-or-later (https://spdx.org/licenses/LGPL-2.0-or-later)
 * PURPOSE:     Test NtUserLoadKeyboardLayoutEx with damaged layout files
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

/*
 * The damaged files are made at run time from the kbdus.dll of this system: each is a copy
 * with one field changed, written to system32 (the loader takes layout files from there only)
 * and loaded the way user32 does. The loader must refuse every damaged file, except one
 * whose change is harmless, which must then work. Each file is deleted afterwards.
 */

#include "../win32nt.h"

typedef HKL (APIENTRY *FN_NtUserLoadKeyboardLayoutEx)(HANDLE, DWORD, PVOID, HKL, PUNICODE_STRING, DWORD, UINT);
typedef PVOID (WINAPI *FN_KbdLayerDescriptor)(VOID);

/* The layout tables as they are in the file (pointers are virtual addresses) */
typedef struct
{
    PVOID pCharModifiers, pVkToWcharTable, pDeadKey, pKeyNames, pKeyNamesExt, pKeyNamesDead;
    USHORT *pusVSCtoVK;
    BYTE bMaxVSCtoVK;
    PVOID pVSCtoVK_E0, pVSCtoVK_E1;
    DWORD fLocaleFlags;
    BYTE nLgMaxd, cbLgEntry;
    PVOID pLigature;
} FILE_KBDTABLES;
typedef struct { PVOID pVkToBit; WORD wMaxModBits; BYTE ModNumber[1]; } FILE_MODIFIERS;
typedef struct { PVOID pVkToWchars; BYTE nModifications, cbSize; } FILE_VK_TO_WCHAR_TABLE;

enum { MAY_LOAD = 1, MUST_LOAD = 2 };

static FN_NtUserLoadKeyboardLayoutEx s_pLoad;
static PBYTE s_pbRaw;
static DWORD s_cbRaw, s_offTable;
static ULONG_PTR s_ImageBase;

static PIMAGE_NT_HEADERS NtOf(PBYTE pb)
{
    return (PIMAGE_NT_HEADERS)(pb + ((PIMAGE_DOS_HEADER)pb)->e_lfanew);
}

/* The section that holds an RVA, and the section .data, of a copy of the file */
static PIMAGE_SECTION_HEADER SectionOf(PBYTE pb, DWORD rva, BOOL bData)
{
    PIMAGE_NT_HEADERS pNt = NtOf(pb);
    PIMAGE_SECTION_HEADER pSec = IMAGE_FIRST_SECTION(pNt);
    WORD i;

    for (i = 0; i < pNt->FileHeader.NumberOfSections; ++i)
    {
        if (bData ? !memcmp(pSec[i].Name, ".data", 6) :
            (rva >= pSec[i].VirtualAddress &&
             rva < pSec[i].VirtualAddress + max(pSec[i].Misc.VirtualSize, pSec[i].SizeOfRawData)))
        {
            return &pSec[i];
        }
    }
    return NULL;
}

/* Where a virtual address of the layout is in the copy of the file */
static PBYTE AtVa(PBYTE pb, PVOID va)
{
    DWORD rva = (DWORD)((ULONG_PTR)va - s_ImageBase);
    PIMAGE_SECTION_HEADER pSec = va ? SectionOf(pb, rva, FALSE) : NULL;
    return pSec ? pb + pSec->PointerToRawData + (rva - pSec->VirtualAddress) : NULL;
}

/* Changes one field of the copy for case n. Returns the description, "" to skip, NULL past the last case. */
static PCSTR Damage(int n, PBYTE pb, int *pExpect)
{
    PIMAGE_NT_HEADERS pNt = NtOf(pb);
    PIMAGE_SECTION_HEADER pData = SectionOf(pb, 0, TRUE);
    FILE_KBDTABLES *t = (FILE_KBDTABLES *)AtVa(pb, (PVOID)(s_ImageBase + s_offTable));
    FILE_MODIFIERS *m = (FILE_MODIFIERS *)AtVa(pb, t->pCharModifiers);
    FILE_VK_TO_WCHAR_TABLE *w = (FILE_VK_TO_WCHAR_TABLE *)AtVa(pb, t->pVkToWcharTable);
    PBYTE pNames = AtVa(pb, t->pKeyNames);

    *pExpect = 0;
    switch (n)
    {
        case 0: *pExpect = MUST_LOAD; return "no change";
        case 1: t->pCharModifiers = NULL; return "pCharModifiers NULL";
        case 2: t->pCharModifiers = (PVOID)(s_ImageBase + pNt->OptionalHeader.SizeOfImage + 0x10000); return "pCharModifiers beyond the image";
        case 3: t->pVkToWcharTable = (PVOID)(s_ImageBase + pNt->OptionalHeader.SizeOfHeaders - 0x10); return "pVkToWcharTable in the headers";
        case 4: t->pKeyNames = (PVOID)((ULONG_PTR)t->pKeyNames + 1); return "pKeyNames misaligned";
        case 5: t->bMaxVSCtoVK = 0; return "bMaxVSCtoVK 0";
        case 6: t->bMaxVSCtoVK = 0xFF; *pExpect = MAY_LOAD; return "bMaxVSCtoVK 0xFF";
        case 7: if (!m) return ""; m->wMaxModBits = 0xFFFF; return "wMaxModBits 0xFFFF";
        case 8: if (!m) return ""; m->ModNumber[1] = 0x40; return "ModNumber[1] 0x40";
        case 9: if (!w) return ""; w->cbSize += 2; return "VK_TO_WCHAR_TABLE cbSize + 2";
        case 10: if (!w) return ""; w->nModifications = 0x20; return "VK_TO_WCHAR_TABLE nModifications 0x20";
        case 11: t->pVSCtoVK_E0 = (PVOID)(s_ImageBase + s_offTable); return "VSC_VK (E0) over the main tables";
        case 12: t->pLigature = t->pKeyNames; t->nLgMaxd = 0; return "pLigature with nLgMaxd 0";
        case 13: ((PIMAGE_DOS_HEADER)pb)->e_lfanew = 0x7FFFFFF0; return "e_lfanew beyond the file";
        case 14: pNt->FileHeader.NumberOfSections = 0xFFFF; return "NumberOfSections 0xFFFF";
        case 15: if (!pData) return ""; pData->PointerToRawData = s_cbRaw + 0x1000; return ".data beyond the file";
        case 16: if (!pData) return ""; pData->Misc.VirtualSize = 0x7FFFFFF0; return ".data VirtualSize 0x7FFFFFF0";
        case 17: pNt->FileHeader.Machine = (pNt->FileHeader.Machine == IMAGE_FILE_MACHINE_I386) ?
                     IMAGE_FILE_MACHINE_AMD64 : IMAGE_FILE_MACHINE_I386; return "Machine of the other architecture";
        case 18: pNt->OptionalHeader.ImageBase += 0x100000; return "ImageBase moved";
        case 19: ((PIMAGE_DOS_HEADER)pb)->e_magic = 0; return "no MZ signature";
        /* A table, a string or a pointer array placed over pointers of another table; the pointer is
         * rebased before the data is measured, or after it */
        case 20: t->pVSCtoVK_E1 = t->pVkToWcharTable; return "VSC_VK (E1) over the VK_TO_WCHAR_TABLE array";
        case 21: t->pDeadKey = t->pVkToWcharTable; return "DEADKEY over the VK_TO_WCHAR_TABLE array";
        case 22: t->pusVSCtoVK = (USHORT *)(s_ImageBase + s_offTable); return "pusVSCtoVK over the main tables";
        case 23: if (!m) return "";
                 /* from the pointer of the first name on: its bytes are entries until a zero byte */
                 m->pVkToBit = (PVOID)((ULONG_PTR)t->pKeyNames + sizeof(PVOID));
                 return "VK_TO_BIT over the pointer of the first key name";
        case 24: if (!w) return "";
                 w->pVkToWchars = (PVOID)((ULONG_PTR)t->pKeyNames + sizeof(PVOID));
                 return "VK_TO_WCHARS over the pointer of the first key name";
        case 25: if (!pNames) return "";
                 /* the first name is the pointer of the second name */
                 *(ULONG_PTR *)(pNames + sizeof(PVOID)) = (ULONG_PTR)t->pKeyNames + 3 * sizeof(PVOID);
                 return "a key name over the pointer of the next one";
        case 26: t->pKeyNamesDead = t->pKeyNames; return "dead key names over the key names";
        case 27: t->pLigature = t->pKeyNames; t->nLgMaxd = 1; t->cbLgEntry = 6; return "LIGATURE1 over the key names";
        case 28: t->pCharModifiers = t->pVkToWcharTable; return "MODIFIERS over the VK_TO_WCHAR_TABLE array";
    }
    return NULL;
}

/* Uses a loaded layout the ways an application can */
static VOID Exercise(HKL hkl)
{
    BYTE ks[256];
    WCHAR buf[8];
    UINT vk, sc, i;

    for (i = 0; i < 2; ++i)
    {
        ZeroMemory(ks, sizeof(ks));
        if (i)
            ks[VK_SHIFT] = 0x80;
        for (vk = 1; vk < 255; ++vk)
        {
            sc = MapVirtualKeyExW(vk, MAPVK_VK_TO_VSC, hkl);
            ToUnicodeEx(vk, sc, ks, buf, _countof(buf), 0, hkl);
        }
    }
    for (sc = 0; sc < 256; ++sc)
        MapVirtualKeyExW(sc, MAPVK_VSC_TO_VK_EX, hkl);
    for (i = 0x20; i < 0x80; ++i)
        VkKeyScanExW((WCHAR)i, hkl);
}

static BOOL ReadUsLayout(PWSTR pszSys)
{
    WCHAR szPath[MAX_PATH];
    HMODULE hMod;
    FN_KbdLayerDescriptor pDesc;
    HANDLE hFile;
    DWORD cbRead;

    if (!GetSystemDirectoryW(pszSys, MAX_PATH - 16))
        return FALSE;
    _snwprintf(szPath, _countof(szPath), L"%s\\kbdus.dll", pszSys);

    hMod = LoadLibraryW(szPath);
    if (!hMod)
        return FALSE;
    pDesc = (FN_KbdLayerDescriptor)GetProcAddress(hMod, "KbdLayerDescriptor");
    if (pDesc)
        s_offTable = (DWORD)((ULONG_PTR)pDesc() - (ULONG_PTR)hMod);
    FreeLibrary(hMod);
    if (!pDesc || !s_offTable || s_offTable > 0xFFFF)
        return FALSE;

    hFile = CreateFileW(szPath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;
    s_cbRaw = GetFileSize(hFile, NULL);
    s_pbRaw = HeapAlloc(GetProcessHeap(), 0, s_cbRaw);
    if (!s_pbRaw || !ReadFile(hFile, s_pbRaw, s_cbRaw, &cbRead, NULL) || cbRead != s_cbRaw)
    {
        CloseHandle(hFile);
        return FALSE;
    }
    CloseHandle(hFile);
    s_ImageBase = (ULONG_PTR)NtOf(s_pbRaw)->OptionalHeader.ImageBase;
    return AtVa(s_pbRaw, (PVOID)(s_ImageBase + s_offTable)) != NULL;
}

START_TEST(NtUserLoadKeyboardLayoutExDamaged)
{
    WCHAR szSys[MAX_PATH], szFile[MAX_PATH], szKLID[16];
    UNICODE_STRING ustrKLID;
    HANDLE hFile;
    PBYTE pb;
    PCSTR pszWhat;
    DWORD cbWritten, dwKLID;
    HKL hkl;
    int n, expect, cRefused = 0;

    s_pLoad = (FN_NtUserLoadKeyboardLayoutEx)NtUserLoadKeyboardLayoutEx;
    if (!ReadUsLayout(szSys))
    {
        skip("Cannot read kbdus.dll\n");
        return;
    }
    pb = HeapAlloc(GetProcessHeap(), 0, s_cbRaw);
    ok(pb != NULL, "HeapAlloc failed\n");
    if (!pb)
        return;

    for (n = 0; ; ++n)
    {
        CopyMemory(pb, s_pbRaw, s_cbRaw);
        pszWhat = Damage(n, pb, &expect);
        if (!pszWhat)
            break;
        if (!*pszWhat)
            continue;

        _snwprintf(szFile, _countof(szFile), L"%s\\kbdtst%02d.dll", szSys, n);
        hFile = CreateFileW(szFile, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
        if (hFile == INVALID_HANDLE_VALUE)
        {
            skip("Cannot write %S (%lu): not an administrator?\n", szFile, GetLastError());
            break;
        }
        ok(WriteFile(hFile, pb, s_cbRaw, &cbWritten, NULL) && cbWritten == s_cbRaw, "WriteFile failed\n");
        CloseHandle(hFile);

        /* A layout id of our own for each case, so that no layout of the user is replaced */
        dwKLID = 0xA0000409 + ((DWORD)n << 16);
        _snwprintf(szKLID, _countof(szKLID), L"%08lX", dwKLID);
        RtlInitUnicodeString(&ustrKLID, szKLID);

        hkl = NULL;
        hFile = CreateFileW(szFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        ok(hFile != INVALID_HANDLE_VALUE, "Case %d: cannot open %S\n", n, szFile);
        if (hFile != INVALID_HANDLE_VALUE)
        {
            hkl = s_pLoad(hFile, s_offTable, NULL, NULL, &ustrKLID, dwKLID, KLF_NOTELLSHELL);
            CloseHandle(hFile);
        }

        if (expect == MUST_LOAD)
            ok(hkl != NULL, "Case %d (%s): not loaded\n", n, pszWhat);
        else if (expect == 0)
            ok(hkl == NULL, "Case %d (%s): loaded\n", n, pszWhat);

        if (hkl)
        {
            Exercise(hkl);
            ok(UnloadKeyboardLayout(hkl), "Case %d: UnloadKeyboardLayout failed\n", n);
        }
        else
        {
            cRefused++;
        }
        ok(DeleteFileW(szFile), "Case %d: cannot delete %S (%lu)\n", n, szFile, GetLastError());
    }

    trace("%d cases, %d refused\n", n, cRefused);
    HeapFree(GetProcessHeap(), 0, pb);
    HeapFree(GetProcessHeap(), 0, s_pbRaw);
}
