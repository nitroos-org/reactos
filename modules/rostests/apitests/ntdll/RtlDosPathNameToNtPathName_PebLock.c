/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     The PEB lock is free after a name that resolves to the current directory has been converted
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

/*
 * The lock is read from its owner field, so nothing here ever waits for it. When this thread still owns it, it is
 * released, so that the rest of the process goes on.
 */
static void CheckLockFree_(int Line, const char *What, const WCHAR *Name)
{
    PRTL_CRITICAL_SECTION Lock = NtCurrentPeb()->FastPebLock;
    HANDLE Self = NtCurrentTeb()->ClientId.UniqueThread;
    LONG Count = 0;

    while (Lock->OwningThread == Self && Count < 16)
    {
        RtlReleasePebLock();
        Count++;
    }
    ok_(__FILE__, Line)(Count == 0, "%s(%s): the PEB lock was still held %ld times\n", What, wine_dbgstr_w(Name), Count);
}
#define CheckLockFree(What, Name) CheckLockFree_(__LINE__, What, Name)

/* Name is relative. ToCurrentDirectory: it resolves to the current directory, written with its trailing backslash */
static void TestName(const WCHAR *Name, BOOL ToCurrentDirectory)
{
    RTL_RELATIVE_NAME_U RelativeName;
    UNICODE_STRING NtName;
    WIN32_FIND_DATAW Data;
    HANDLE Handle;
    BOOLEAN Ret;

    RtlFillMemory(&RelativeName, sizeof(RelativeName), 0x55);
    Ret = RtlDosPathNameToNtPathName_U(Name, &NtName, NULL, &RelativeName);
    CheckLockFree("RtlDosPathNameToNtPathName_U", Name);
    ok(Ret, "%s: not converted\n", wine_dbgstr_w(Name));
    if (Ret)
    {
        if (ToCurrentDirectory)
        {
            ok(RelativeName.ContainingDirectory == NtCurrentPeb()->ProcessParameters->CurrentDirectory.Handle,
               "%s: directory %p\n", wine_dbgstr_w(Name), RelativeName.ContainingDirectory);
            ok(RelativeName.RelativeName.Length == 0, "%s: relative name of %u bytes\n",
               wine_dbgstr_w(Name), RelativeName.RelativeName.Length);
        }
        else
        {
            ok(RelativeName.ContainingDirectory == NULL, "%s: directory %p\n",
               wine_dbgstr_w(Name), RelativeName.ContainingDirectory);
        }
        ok(RelativeName.CurDirRef == NULL, "%s: reference %p\n", wine_dbgstr_w(Name), RelativeName.CurDirRef);
        RtlFreeUnicodeString(&NtName);
    }

    /* The variant which also takes a reference on the current directory */
    RtlDoesFileExists_U(Name);
    CheckLockFree("RtlDoesFileExists_U", Name);

    Handle = FindFirstFileW(Name, &Data);
    CheckLockFree("FindFirstFileW", Name);
    if (Handle != INVALID_HANDLE_VALUE)
        FindClose(Handle);

    /* Never removes anything: the name is a directory */
    Ret = DeleteFileW(Name);
    CheckLockFree("DeleteFileW", Name);
    ok(!Ret, "%s: a directory was deleted\n", wine_dbgstr_w(Name));

    Handle = FindFirstChangeNotificationW(Name, FALSE, FILE_NOTIFY_CHANGE_FILE_NAME);
    CheckLockFree("FindFirstChangeNotificationW", Name);
    if (Handle != INVALID_HANDLE_VALUE)
        FindCloseChangeNotification(Handle);
}

START_TEST(RtlDosPathNameToNtPathName_PebLock)
{
    WCHAR Saved[MAX_PATH], Temp[MAX_PATH], Root[4];
    BOOL Ret;

    CheckLockFree("start", L"");
    ok(GetCurrentDirectoryW(_countof(Saved), Saved) != 0, "GetCurrentDirectoryW failed: %lu\n", GetLastError());
    ok(GetTempPathW(_countof(Temp), Temp) != 0, "GetTempPathW failed: %lu\n", GetLastError());

    /* A directory that is not a root */
    Ret = SetCurrentDirectoryW(Temp);
    ok(Ret, "SetCurrentDirectoryW(%s) failed: %lu\n", wine_dbgstr_w(Temp), GetLastError());
    if (Ret)
    {
        CreateDirectoryW(L"peblock", NULL);
        Ret = SetCurrentDirectoryW(L"peblock");
        ok(Ret, "SetCurrentDirectoryW failed: %lu\n", GetLastError());
    }
    if (Ret)
    {
        CreateDirectoryW(L"sub", NULL);
        TestName(L".\\", TRUE);
        TestName(L"./", TRUE);
        TestName(L"sub\\..\\", TRUE);
        TestName(L".", FALSE);
        TestName(L"sub", FALSE);
        RemoveDirectoryW(L"sub");
        SetCurrentDirectoryW(Temp);
        RemoveDirectoryW(L"peblock");
    }

    /* The root of a drive, where "." is the current directory as written */
    Root[0] = Temp[0];
    Root[1] = L':';
    Root[2] = L'\\';
    Root[3] = UNICODE_NULL;
    Ret = SetCurrentDirectoryW(Root);
    ok(Ret, "SetCurrentDirectoryW(%s) failed: %lu\n", wine_dbgstr_w(Root), GetLastError());
    if (Ret)
    {
        TestName(L".", TRUE);
        TestName(L".\\", TRUE);
        TestName(L"..", TRUE);
    }

    SetCurrentDirectoryW(Saved);
}
