/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.0-or-later (https://spdx.org/licenses/LGPL-2.0-or-later)
 * PURPOSE:     Test for the layout name of NtUserLoadKeyboardLayoutEx
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "../win32nt.h"
#include <pseh/pseh2.h>

typedef HKL (APIENTRY *FN_NtUserLoadKeyboardLayoutEx)(HANDLE, DWORD, PVOID, HKL, PUNICODE_STRING, DWORD, UINT);
typedef PVOID (WINAPI *FN_KbdLayerDescriptor)(VOID);

#define US_HKL 0x04090409

static FN_NtUserLoadKeyboardLayoutEx s_pLoad;
static DWORD s_offTable;
static WCHAR s_szFile[MAX_PATH];

/* The offset of the layout tables in kbdus.dll, as user32 passes it */
static BOOL GetUsLayout(VOID)
{
    HMODULE hMod;
    FN_KbdLayerDescriptor pDesc;

    if (!GetSystemDirectoryW(s_szFile, MAX_PATH - 12))
        return FALSE;
    wcscat(s_szFile, L"\\kbdus.dll");

    hMod = LoadLibraryW(s_szFile);
    if (!hMod)
        return FALSE;
    pDesc = (FN_KbdLayerDescriptor)GetProcAddress(hMod, "KbdLayerDescriptor");
    if (pDesc)
        s_offTable = (DWORD)((ULONG_PTR)pDesc() - (ULONG_PTR)hMod);
    FreeLibrary(hMod);
    return pDesc != NULL && s_offTable != 0 && s_offTable <= 0xFFFF;
}

/* Calls NtUserLoadKeyboardLayoutEx for the US layout with the given layout name.
   Returns the HKL; *pbFault tells whether the call raised an exception in the caller. */
static HKL Load(PUNICODE_STRING pustrKLID, BOOL *pbFault)
{
    HANDLE hFile;
    HKL hkl = NULL;

    *pbFault = FALSE;
    hFile = CreateFileW(s_szFile, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return NULL;

    SetLastError(0xdeadbeef);
    _SEH2_TRY
    {
        hkl = s_pLoad(hFile, s_offTable, NULL, NULL, pustrKLID, US_HKL, KLF_NOTELLSHELL);
    }
    _SEH2_EXCEPT(EXCEPTION_EXECUTE_HANDLER)
    {
        *pbFault = TRUE;
    }
    _SEH2_END;

    trace("hkl %p, error %lu\n", hkl, GetLastError());
    CloseHandle(hFile); /* an older win32k closes it itself: the result is not checked */
    return hkl;
}

START_TEST(NtUserLoadKeyboardLayoutEx)
{
    SYSTEM_INFO si;
    PBYTE pb;
    DWORD dwOld;
    SIZE_T cbPage;
    UNICODE_STRING ustr;
    WCHAR szKLID[KL_NAMELENGTH] = L"00000409";
    BOOL bFault;
    HKL hkl;

    s_pLoad = (FN_NtUserLoadKeyboardLayoutEx)NtUserLoadKeyboardLayoutEx;
    if (!GetUsLayout())
    {
        skip("kbdus.dll not usable\n");
        return;
    }

    /* Two pages: the first readable, the second not */
    GetSystemInfo(&si);
    cbPage = si.dwPageSize;
    pb = VirtualAlloc(NULL, 2 * cbPage, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    ok(pb != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!pb)
        return;
    ok(VirtualProtect(pb + cbPage, cbPage, PAGE_NOACCESS, &dwOld), "VirtualProtect failed: %lu\n", GetLastError());

    /* A normal layout name loads */
    RtlInitUnicodeString(&ustr, szKLID);
    hkl = Load(&ustr, &bFault);
    ok_int(bFault, FALSE);
    ok(hkl == UlongToHandle(US_HKL), "hkl was %p\n", hkl);

    /* The buffer of the name is unreadable */
    ustr.Buffer = (PWSTR)(pb + cbPage);
    ustr.Length = 8 * sizeof(WCHAR);
    ustr.MaximumLength = KL_NAMELENGTH * sizeof(WCHAR);
    hkl = Load(&ustr, &bFault);
    ok_int(bFault, FALSE);
    ok(hkl == NULL, "hkl was %p\n", hkl);

    /* The length of the name runs past the readable memory */
    ustr.Buffer = (PWSTR)(pb + cbPage - 4 * sizeof(WCHAR));
    memcpy(ustr.Buffer, L"0000", 4 * sizeof(WCHAR));
    ustr.Length = 8 * sizeof(WCHAR);
    ustr.MaximumLength = 8 * sizeof(WCHAR);
    hkl = Load(&ustr, &bFault);
    ok_int(bFault, FALSE);
    ok(hkl == NULL, "hkl was %p\n", hkl);

    /* No buffer for a name of 8 characters */
    ustr.Buffer = NULL;
    ustr.Length = 8 * sizeof(WCHAR);
    ustr.MaximumLength = 8 * sizeof(WCHAR);
    hkl = Load(&ustr, &bFault);
    ok_int(bFault, FALSE);
    ok(hkl == NULL, "hkl was %p\n", hkl);

    /* The UNICODE_STRING itself is unreadable */
    hkl = Load((PUNICODE_STRING)(pb + cbPage), &bFault);
    ok_int(bFault, FALSE);
    ok(hkl == NULL, "hkl was %p\n", hkl);

    /* The UNICODE_STRING itself runs past the readable memory */
    hkl = Load((PUNICODE_STRING)(pb + cbPage - sizeof(USHORT) * 2), &bFault);
    ok_int(bFault, FALSE);
    ok(hkl == NULL, "hkl was %p\n", hkl);

    /* A normal layout name still loads */
    RtlInitUnicodeString(&ustr, szKLID);
    hkl = Load(&ustr, &bFault);
    ok_int(bFault, FALSE);
    ok(hkl == UlongToHandle(US_HKL), "hkl was %p\n", hkl);

    VirtualFree(pb, 0, MEM_RELEASE);
}
