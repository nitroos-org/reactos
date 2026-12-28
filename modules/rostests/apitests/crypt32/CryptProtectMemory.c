/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     CryptProtectMemory hides a buffer and CryptUnprotectMemory gives it back
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include <apitest.h>
#include <windef.h>
#include <winbase.h>
#include <wincrypt.h>

/* wincrypt.h has the flags only */
BOOL WINAPI CryptProtectMemory(PVOID Data, DWORD Length, DWORD Flags);
BOOL WINAPI CryptUnprotectMemory(PVOID Data, DWORD Length, DWORD Flags);

static void TestFlag(DWORD Flags)
{
    static const DWORD Lengths[] = { 8, 16, 24, 32, 40, 4096 };
    BYTE Plain[4096], Buffer[4096 + 1];
    DWORD i;
    BOOL Ret;

    for (i = 0; i < sizeof(Plain); i++)
        Plain[i] = (BYTE)(i * 7 + 1);

    for (i = 0; i < _countof(Lengths); i++)
    {
        DWORD Length = Lengths[i];

        CopyMemory(Buffer, Plain, sizeof(Plain));
        Buffer[Length] = 0xA5;

        Ret = CryptProtectMemory(Buffer, Length, Flags);
        ok(Ret, "Flags %lu, %lu bytes: protect failed, error %lu\n", Flags, Length, GetLastError());
        ok(memcmp(Buffer, Plain, Length) != 0, "Flags %lu, %lu bytes: the buffer did not change\n", Flags, Length);
        ok(memcmp(Buffer + Length - 8, Plain + Length - 8, 8) != 0,
           "Flags %lu, %lu bytes: the last block did not change\n", Flags, Length);
        ok(Buffer[Length] == 0xA5, "Flags %lu, %lu bytes: written behind the buffer\n", Flags, Length);

        Ret = CryptUnprotectMemory(Buffer, Length, Flags);
        ok(Ret, "Flags %lu, %lu bytes: unprotect failed, error %lu\n", Flags, Length, GetLastError());
        ok(memcmp(Buffer, Plain, Length) == 0, "Flags %lu, %lu bytes: the buffer is not restored\n", Flags, Length);
        ok(Buffer[Length] == 0xA5, "Flags %lu, %lu bytes: written behind the buffer\n", Flags, Length);
    }
}

static void TestRefused(DWORD Length, DWORD Flags)
{
    BYTE Plain[32], Buffer[32];
    DWORD Error;
    BOOL Ret;

    FillMemory(Plain, sizeof(Plain), 0x5A);
    CopyMemory(Buffer, Plain, sizeof(Plain));

    SetLastError(0xdeadbeef);
    Ret = CryptProtectMemory(Buffer, Length, Flags);
    Error = GetLastError();
    ok(!Ret, "Flags %lx, %lu bytes: protected\n", Flags, Length);
    ok(Error == ERROR_INVALID_PARAMETER, "Flags %lx, %lu bytes: protect error %lu\n", Flags, Length, Error);
    ok(memcmp(Buffer, Plain, sizeof(Plain)) == 0, "Flags %lx, %lu bytes: the buffer changed\n", Flags, Length);

    SetLastError(0xdeadbeef);
    Ret = CryptUnprotectMemory(Buffer, Length, Flags);
    Error = GetLastError();
    ok(!Ret, "Flags %lx, %lu bytes: unprotected\n", Flags, Length);
    ok(Error == ERROR_INVALID_PARAMETER, "Flags %lx, %lu bytes: unprotect error %lu\n", Flags, Length, Error);
    ok(memcmp(Buffer, Plain, sizeof(Plain)) == 0, "Flags %lx, %lu bytes: the buffer changed\n", Flags, Length);
}

static const CHAR SharedText[32] = "A fixed text for two processes";

typedef struct _SHARED_DATA
{
    BYTE Buffer[sizeof(SharedText)];
    DWORD Flags;
    BOOL Done;
    BOOL SameText;
} SHARED_DATA;

/* The other process: opens the buffer in the inherited section and says whether it got the text */
static void OpenInChild(const char *Handle)
{
    SHARED_DATA *Shared;

    Shared = MapViewOfFile((HANDLE)(ULONG_PTR)strtoul(Handle, NULL, 16), FILE_MAP_WRITE, 0, 0, sizeof(*Shared));
    if (!Shared)
        ExitProcess(1);

    CryptUnprotectMemory(Shared->Buffer, sizeof(Shared->Buffer), Shared->Flags);
    Shared->SameText = (memcmp(Shared->Buffer, SharedText, sizeof(SharedText)) == 0);
    Shared->Done = TRUE;
    ExitProcess(0);
}

static void TestOtherProcess(DWORD Flags, BOOL Opens)
{
    SECURITY_ATTRIBUTES Inherit = { sizeof(Inherit), NULL, TRUE };
    STARTUPINFOA Startup = { sizeof(Startup) };
    PROCESS_INFORMATION Process;
    CHAR Program[MAX_PATH], CommandLine[MAX_PATH + 64];
    SHARED_DATA *Shared;
    HANDLE Section;
    DWORD Wait;
    BOOL Ret;

    Section = CreateFileMappingA(INVALID_HANDLE_VALUE, &Inherit, PAGE_READWRITE, 0, sizeof(*Shared), NULL);
    ok(Section != NULL, "Flags %lu: no section, error %lu\n", Flags, GetLastError());
    if (!Section)
        return;
    Shared = MapViewOfFile(Section, FILE_MAP_WRITE, 0, 0, sizeof(*Shared));
    ok(Shared != NULL, "Flags %lu: no view, error %lu\n", Flags, GetLastError());
    if (!Shared)
    {
        CloseHandle(Section);
        return;
    }

    CopyMemory(Shared->Buffer, SharedText, sizeof(SharedText));
    Shared->Flags = Flags;
    Ret = CryptProtectMemory(Shared->Buffer, sizeof(Shared->Buffer), Flags);
    ok(Ret, "Flags %lu: protect failed, error %lu\n", Flags, GetLastError());

    GetModuleFileNameA(NULL, Program, _countof(Program));
    sprintf(CommandLine, "\"%s\" CryptProtectMemory section:%lx", Program, (ULONG)(ULONG_PTR)Section);
    Ret = CreateProcessA(Program, CommandLine, NULL, NULL, TRUE, 0, NULL, NULL, &Startup, &Process);
    ok(Ret, "Flags %lu: no second process, error %lu\n", Flags, GetLastError());
    if (Ret)
    {
        Wait = WaitForSingleObject(Process.hProcess, 20000);
        ok(Wait == WAIT_OBJECT_0, "Flags %lu: the second process did not end\n", Flags);
        if (Wait != WAIT_OBJECT_0)
            TerminateProcess(Process.hProcess, 1);
        ok(Shared->Done, "Flags %lu: the second process did not try\n", Flags);
        if (Shared->Done)
        {
            ok(Shared->SameText == Opens, "Flags %lu: the second process %s the text\n", Flags,
               Shared->SameText ? "got" : "did not get");
        }
        CloseHandle(Process.hThread);
        CloseHandle(Process.hProcess);
    }

    UnmapViewOfFile(Shared);
    CloseHandle(Section);
}

START_TEST(CryptProtectMemory)
{
    static const DWORD Lengths[] = { 0, 1, 7, 9, 15, 17, 31 };
    static const DWORD Flags[] = { 3, 8, 0x80000000, 0xffffffff };
    const char *Handle;
    DWORD i;

    Handle = strstr(GetCommandLineA(), " section:");
    if (Handle)
        OpenInChild(Handle + strlen(" section:"));

    TestFlag(CRYPTPROTECTMEMORY_SAME_PROCESS);
    TestFlag(CRYPTPROTECTMEMORY_CROSS_PROCESS);
    TestFlag(CRYPTPROTECTMEMORY_SAME_LOGON);

    for (i = 0; i < _countof(Lengths); i++)
    {
        TestRefused(Lengths[i], CRYPTPROTECTMEMORY_SAME_PROCESS);
        TestRefused(Lengths[i], CRYPTPROTECTMEMORY_SAME_LOGON);
    }
    for (i = 0; i < _countof(Flags); i++)
        TestRefused(16, Flags[i]);

    /* Our choice, not the Windows answer: Windows 10 encrypts with flag 4 */
    TestRefused(16, 4);

    TestOtherProcess(CRYPTPROTECTMEMORY_SAME_PROCESS, FALSE);
    TestOtherProcess(CRYPTPROTECTMEMORY_CROSS_PROCESS, TRUE);
}
