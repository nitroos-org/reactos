/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Test cached file writes when the memory manager gets no rmap entry from the pool
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Debug builds of the kernel make the pages of a file whose name ends in MmDbgFailRmap.tmp resident while the pool
 * gives the thread no rmap entry (as when nonpaged pool is short). A page that becomes part of the file's section
 * gets such an entry (its association with the section), on a path that cannot fail. Cached writes of such files,
 * and reading the data back, must work. Before the fix the system stopped (MEMORY_MANAGEMENT in MmInsertRmap).
 * Without the hook (Release builds) the rows only check the data.
 */

#include "precomp.h"

#define CHUNK 4096
#define CHUNKS 32
#define ROUNDS 4

static
VOID
Fill(
    _Out_writes_bytes_(CHUNK) PUCHAR Buffer,
    _In_ ULONG Seed)
{
    ULONG i;

    for (i = 0; i < CHUNK; i++)
        Buffer[i] = (UCHAR)(Seed * 13 + i * 7);
}

START_TEST(RmapEntryFailure)
{
    WCHAR TempDir[MAX_PATH], Path[MAX_PATH];
    UCHAR Data[CHUNK], Check[CHUNK];
    HANDLE File;
    DWORD Done;
    ULONG Round, i, Bad;
    BOOL Ret;

    ok(GetTempPathW(MAX_PATH, TempDir) != 0, "GetTempPathW failed: %lu\n", GetLastError());

    for (Round = 0; Round < ROUNDS; Round++)
    {
        _snwprintf(Path, MAX_PATH, L"%ls%lu-%lu-MmDbgFailRmap.tmp", TempDir, GetCurrentProcessId(), Round);
        DeleteFileW(Path);

        File = CreateFileW(Path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL, CREATE_ALWAYS, 0, NULL);
        ok(File != INVALID_HANDLE_VALUE, "round %lu: CreateFileW failed: %lu\n", Round, GetLastError());
        if (File == INVALID_HANDLE_VALUE)
            continue;

        /* Cached writes: each new page of the file's section gets its rmap entry */
        for (i = 0; i < CHUNKS; i++)
        {
            Fill(Data, Round * CHUNKS + i);
            Ret = WriteFile(File, Data, CHUNK, &Done, NULL);
            ok(Ret && Done == CHUNK, "round %lu: write %lu: ret %d done %lu error %lu\n", Round, i, Ret, Done,
               GetLastError());
            if (!Ret)
                break;
        }

        /* The data reads back, through the cache and after a flush */
        for (Bad = 0, i = 0; i < CHUNKS; i++)
        {
            SetFilePointer(File, i * CHUNK, NULL, FILE_BEGIN);
            Fill(Data, Round * CHUNKS + i);
            ZeroMemory(Check, CHUNK);
            Ret = ReadFile(File, Check, CHUNK, &Done, NULL);
            if (!Ret || Done != CHUNK || memcmp(Check, Data, CHUNK))
                Bad++;
        }
        ok(Bad == 0, "round %lu: %lu chunks read back wrong\n", Round, Bad);
        ok(FlushFileBuffers(File), "round %lu: FlushFileBuffers failed: %lu\n", Round, GetLastError());
        CloseHandle(File);

        File = CreateFileW(Path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL,
                           OPEN_EXISTING, 0, NULL);
        ok(File != INVALID_HANDLE_VALUE, "round %lu: reopen failed: %lu\n", Round, GetLastError());
        if (File != INVALID_HANDLE_VALUE)
        {
            for (Bad = 0, i = 0; i < CHUNKS; i++)
            {
                Fill(Data, Round * CHUNKS + i);
                Ret = ReadFile(File, Check, CHUNK, &Done, NULL);
                if (!Ret || Done != CHUNK || memcmp(Check, Data, CHUNK))
                    Bad++;
            }
            ok(Bad == 0, "round %lu: %lu chunks wrong after reopening\n", Round, Bad);
            CloseHandle(File);
        }
        ok(DeleteFileW(Path), "round %lu: DeleteFileW failed: %lu\n", Round, GetLastError());
    }
}
