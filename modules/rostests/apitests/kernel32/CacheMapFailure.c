/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test cached file I/O when the cache manager cannot create the section of a file
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Debug builds of the kernel do not create the cache section of a file whose name ends in
 * CcDbgFailSection.tmp (as when the paged pool is short). Cached reads and writes of such a file must fail
 * with ERROR_NO_SYSTEM_RESOURCES every time, also from several handles at once, while non-cached I/O works;
 * the same file under another name is cached normally afterwards. The test skips when the kernel does not
 * fail that section (Release builds).
 */

#include "precomp.h"

#define CHUNK 4096
#define READERS 4
#define READER_ROUNDS 100

static WCHAR FailPath[MAX_PATH];
static LONG ReaderFailures, ReaderOthers, ReaderSuccesses;
static DWORD ReaderOtherError;

static
VOID
Fill(
    _Out_writes_bytes_(CHUNK) PUCHAR Buffer,
    _In_ UCHAR Seed)
{
    ULONG i;

    for (i = 0; i < CHUNK; i++)
        Buffer[i] = (UCHAR)(Seed + i * 7);
}

static
DWORD
WINAPI
ReaderThread(
    _In_ PVOID Parameter)
{
    UCHAR Buffer[CHUNK];
    ULONG i;
    DWORD Read, Error;

    UNREFERENCED_PARAMETER(Parameter);

    for (i = 0; i < READER_ROUNDS; i++)
    {
        HANDLE File = CreateFileW(FailPath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  NULL, OPEN_EXISTING, 0, NULL);
        if (File == INVALID_HANDLE_VALUE)
        {
            InterlockedIncrement(&ReaderOthers);
            ReaderOtherError = GetLastError();
            continue;
        }
        if (ReadFile(File, Buffer, CHUNK, &Read, NULL))
        {
            InterlockedIncrement(&ReaderSuccesses);
        }
        else
        {
            Error = GetLastError();
            if (Error == ERROR_NO_SYSTEM_RESOURCES)
                InterlockedIncrement(&ReaderFailures);
            else
            {
                InterlockedIncrement(&ReaderOthers);
                ReaderOtherError = Error;
            }
        }
        CloseHandle(File);
    }
    return 0;
}

START_TEST(CacheMapFailure)
{
    WCHAR TempDir[MAX_PATH], OtherPath[MAX_PATH];
    UCHAR Data[CHUNK], Check[CHUNK];
    PUCHAR Aligned;
    HANDLE File, Threads[READERS];
    DWORD Done, Error, Wait;
    BOOL Ret;
    ULONG i;

    ok(GetTempPathW(MAX_PATH, TempDir) != 0, "GetTempPathW failed: %lu\n", GetLastError());
    _snwprintf(FailPath, MAX_PATH, L"%ls%lu-CcDbgFailSection.tmp", TempDir, GetCurrentProcessId());
    _snwprintf(OtherPath, MAX_PATH, L"%ls%lu-CacheMapFailure.tmp", TempDir, GetCurrentProcessId());
    DeleteFileW(FailPath);
    DeleteFileW(OtherPath);

    /* A cached write: the first one needs the section */
    File = CreateFileW(FailPath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, CREATE_ALWAYS, 0, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW failed: %lu\n", GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    Fill(Data, 0x11);
    SetLastError(0xdeadbeef);
    Ret = WriteFile(File, Data, CHUNK, &Done, NULL);
    Error = GetLastError();
    if (Ret)
    {
        skip("The kernel created the cache section (no failure injection in this build)\n");
        CloseHandle(File);
        DeleteFileW(FailPath);
        return;
    }
    ok(Error == ERROR_NO_SYSTEM_RESOURCES, "WriteFile: error %lu, expected ERROR_NO_SYSTEM_RESOURCES\n", Error);

    /* Again on the same handle: nothing of the first attempt is left over */
    for (i = 0; i < 20; i++)
    {
        SetLastError(0xdeadbeef);
        Ret = WriteFile(File, Data, CHUNK, &Done, NULL);
        Error = GetLastError();
        if (Ret || Error != ERROR_NO_SYSTEM_RESOURCES)
            break;
    }
    ok(i == 20, "write %lu: ret %d error %lu, expected failure with ERROR_NO_SYSTEM_RESOURCES\n", i, Ret, Error);
    CloseHandle(File);

    /* Non-cached I/O does not need the section */
    Aligned = VirtualAlloc(NULL, CHUNK, MEM_COMMIT, PAGE_READWRITE);
    ok(Aligned != NULL, "VirtualAlloc failed: %lu\n", GetLastError());
    if (!Aligned)
        goto Cleanup;
    File = CreateFileW(FailPath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                       NULL, OPEN_EXISTING, FILE_FLAG_NO_BUFFERING | FILE_FLAG_WRITE_THROUGH, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW (no buffering) failed: %lu\n", GetLastError());
    if (File != INVALID_HANDLE_VALUE)
    {
        memcpy(Aligned, Data, CHUNK);
        Ret = WriteFile(File, Aligned, CHUNK, &Done, NULL);
        ok(Ret && Done == CHUNK, "non-cached WriteFile: ret %d done %lu error %lu\n", Ret, Done, GetLastError());
        SetFilePointer(File, 0, NULL, FILE_BEGIN);
        ZeroMemory(Aligned, CHUNK);
        Ret = ReadFile(File, Aligned, CHUNK, &Done, NULL);
        ok(Ret && Done == CHUNK, "non-cached ReadFile: ret %d done %lu error %lu\n", Ret, Done, GetLastError());
        ok(!memcmp(Aligned, Data, CHUNK), "non-cached ReadFile: wrong data\n");
        CloseHandle(File);
    }
    VirtualFree(Aligned, 0, MEM_RELEASE);

    /* Cached reads from several handles at once: the openers that wait for a creation that fails go on */
    ReaderFailures = ReaderOthers = ReaderSuccesses = 0;
    for (i = 0; i < READERS; i++)
    {
        Threads[i] = CreateThread(NULL, 0, ReaderThread, NULL, 0, NULL);
        ok(Threads[i] != NULL, "CreateThread failed: %lu\n", GetLastError());
    }
    for (i = 0; i < READERS; i++)
    {
        if (!Threads[i])
            continue;
        Wait = WaitForSingleObject(Threads[i], 60000);
        ok(Wait == WAIT_OBJECT_0, "reader %lu did not finish: %lu\n", i, Wait);
        CloseHandle(Threads[i]);
    }
    ok(ReaderFailures == READERS * READER_ROUNDS, "cached reads failing with ERROR_NO_SYSTEM_RESOURCES: %ld of %d\n",
       ReaderFailures, READERS * READER_ROUNDS);
    ok(ReaderSuccesses == 0, "cached reads that succeeded: %ld\n", ReaderSuccesses);
    ok(ReaderOthers == 0, "other results: %ld (last error %lu)\n", ReaderOthers, ReaderOtherError);

    /* Under another name the file is cached normally and has the data written without the cache */
    Ret = MoveFileW(FailPath, OtherPath);
    ok(Ret, "MoveFileW failed: %lu\n", GetLastError());
    if (Ret)
    {
        File = CreateFileW(OtherPath, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        ok(File != INVALID_HANDLE_VALUE, "CreateFileW (renamed) failed: %lu\n", GetLastError());
        if (File != INVALID_HANDLE_VALUE)
        {
            ZeroMemory(Check, CHUNK);
            Ret = ReadFile(File, Check, CHUNK, &Done, NULL);
            ok(Ret && Done == CHUNK, "cached ReadFile (renamed): ret %d done %lu error %lu\n", Ret, Done, GetLastError());
            ok(!memcmp(Check, Data, CHUNK), "cached ReadFile (renamed): wrong data\n");
            Fill(Data, 0x5A);
            SetFilePointer(File, 0, NULL, FILE_BEGIN);
            Ret = WriteFile(File, Data, CHUNK, &Done, NULL);
            ok(Ret && Done == CHUNK, "cached WriteFile (renamed): ret %d done %lu error %lu\n", Ret, Done, GetLastError());
            SetFilePointer(File, 0, NULL, FILE_BEGIN);
            ZeroMemory(Check, CHUNK);
            Ret = ReadFile(File, Check, CHUNK, &Done, NULL);
            ok(Ret && Done == CHUNK && !memcmp(Check, Data, CHUNK), "cached read back (renamed) failed or wrong\n");
            CloseHandle(File);
        }
    }

Cleanup:
    DeleteFileW(FailPath);
    ok(DeleteFileW(OtherPath) || GetLastError() == ERROR_FILE_NOT_FOUND, "DeleteFileW failed: %lu\n", GetLastError());
}
