/*
 * PROJECT:     ReactOS Setup Library - Unit-tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Tests for the recognition of an installation from its kernel and ntdll.dll
 */

#include "precomp.h"

#include <utils/osdetect.h>

/* What a system file of the built tree looks like */
typedef enum _IMAGE_STATE
{
    Whole,
    CutShort,   /* what an interrupted copy leaves: no longer an image with a company name */
    Missing,
    Foreign     /* whole, but of another company */
} IMAGE_STATE;

static WCHAR TestRoot[MAX_PATH];

static void
MakeImage(PCWSTR Name, IMAGE_STATE State)
{
    WCHAR Source[MAX_PATH], Target[MAX_PATH];
    HANDLE File;
    DWORD Size, Done, i;
    PBYTE Buffer;

    _snwprintf(Target, ARRAYSIZE(Target), L"%s\\System32\\%s", TestRoot, Name);
    DeleteFileW(Target);
    if (State == Missing)
        return;

    GetSystemDirectoryW(Source, ARRAYSIZE(Source));
    lstrcatW(Source, L"\\");
    lstrcatW(Source, Name);
    File = CreateFileW(Source, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "cannot open %ls\n", Source);
    if (File == INVALID_HANDLE_VALUE)
        return;
    Size = GetFileSize(File, NULL);
    Buffer = HeapAlloc(GetProcessHeap(), 0, Size);
    ok(Buffer && ReadFile(File, Buffer, Size, &Done, NULL) && Done == Size, "cannot read %ls\n", Source);
    CloseHandle(File);
    if (!Buffer)
        return;

    if (State == CutShort)
    {
        Size = 512;
    }
    else if (State == Foreign)
    {
        static const WCHAR Ours[] = L"ReactOS";

        for (i = 0; i + sizeof(Ours) - sizeof(WCHAR) <= Size; i++)
        {
            if (!memcmp(Buffer + i, Ours, sizeof(Ours) - sizeof(WCHAR)))
                ((PWCHAR)(Buffer + i))[0] = L'X';
        }
    }

    File = CreateFileW(Target, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "cannot create %ls\n", Target);
    if (File != INVALID_HANDLE_VALUE)
    {
        ok(WriteFile(File, Buffer, Size, &Done, NULL) && Done == Size, "cannot write %ls\n", Target);
        CloseHandle(File);
    }
    HeapFree(GetProcessHeap(), 0, Buffer);
}

static void
Test(int Line, IMAGE_STATE Kernel, IMAGE_STATE NtDll, BOOLEAN Expected)
{
    UNICODE_STRING NtRoot, Vendor;
    WCHAR VendorBuffer[MAX_PATH];
    USHORT Machine = 0;
    BOOLEAN Result;

    MakeImage(L"ntoskrnl.exe", Kernel);
    MakeImage(L"ntdll.dll", NtDll);

    ok(RtlDosPathNameToNtPathName_U(TestRoot, &NtRoot, NULL, NULL), "no NT path\n");
    RtlInitEmptyUnicodeString(&Vendor, VendorBuffer, sizeof(VendorBuffer));
    Result = IsValidNTOSInstallation(&NtRoot, &Machine, &Vendor);
    ok(Result == Expected, "Line %d: recognised %d, expected %d\n", Line, Result, Expected);
    RtlFreeUnicodeString(&NtRoot);
}

START_TEST(RecognizeInstall)
{
    static const PCWSTR Directories[] = { L"", L"\\System32", L"\\System32\\drivers", L"\\System32\\config" };
    WCHAR Path[MAX_PATH];
    int i;

    GetTempPathW(ARRAYSIZE(Path), Path);
    _snwprintf(TestRoot, ARRAYSIZE(TestRoot), L"%srecognize-install", Path);
    for (i = 0; i < ARRAYSIZE(Directories); i++)
    {
        _snwprintf(Path, ARRAYSIZE(Path), L"%s%s", TestRoot, Directories[i]);
        CreateDirectoryW(Path, NULL);
    }

    Test(__LINE__, Whole, Whole, TRUE);
    /* An interrupted update: the installation is still offered for repair */
    Test(__LINE__, Whole, CutShort, TRUE);
    Test(__LINE__, Whole, Missing, TRUE);
    Test(__LINE__, CutShort, Whole, TRUE);
    Test(__LINE__, Missing, Whole, TRUE);
    Test(__LINE__, CutShort, CutShort, FALSE);
    /* Only our own kernel stands for the installation alone */
    Test(__LINE__, Foreign, CutShort, FALSE);

    MakeImage(L"ntoskrnl.exe", Missing);
    MakeImage(L"ntdll.dll", Missing);
    for (i = ARRAYSIZE(Directories) - 1; i >= 0; i--)
    {
        _snwprintf(Path, ARRAYSIZE(Path), L"%s%s", TestRoot, Directories[i]);
        RemoveDirectoryW(Path);
    }
}
