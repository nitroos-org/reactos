/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     A DOS name that starts with \??\ is an NT name: the file functions take it as it is
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * \??\C:\Windows is opened as it is; its full path name is that of a rooted path without a drive (C:\??\C:\Windows).
 * Nothing in such a name is resolved, so a ".." in it is no valid name (error 123, ERROR_INVALID_NAME), whether the
 * file functions or the native open is used.
 */

#include "precomp.h"
#include <winuser.h>

#include <ndk/iofuncs.h>
#include <ndk/rtlfuncs.h>

START_TEST(DosNtNamePrefix)
{
    WCHAR Windows[MAX_PATH], Name[MAX_PATH + 16], Full[MAX_PATH], Expected[MAX_PATH + 16], Current[MAX_PATH];
    WCHAR DriveRoot[4];
    UNICODE_STRING NtName;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK IoStatus;
    HANDLE File;
    NTSTATUS Status;
    DWORD Length, Attrs;

    GetWindowsDirectoryW(Windows, ARRAYSIZE(Windows));
    GetCurrentDirectoryW(ARRAYSIZE(Current), Current);

    /* The directory itself */
    wsprintfW(Name, L"\\??\\%ls", Windows);
    File = CreateFileW(Name, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(File != INVALID_HANDLE_VALUE, "CreateFileW(%ls) failed: %lu\n", Name, GetLastError());
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    Attrs = GetFileAttributesW(Name);
    ok(Attrs != INVALID_FILE_ATTRIBUTES && (Attrs & FILE_ATTRIBUTE_DIRECTORY),
       "GetFileAttributesW(%ls) = 0x%lx, error %lu\n", Name, Attrs, GetLastError());

    /* The full path name is that of a rooted path on the current drive */
    DriveRoot[0] = Current[0];
    DriveRoot[1] = L':';
    DriveRoot[2] = 0;
    wsprintfW(Expected, L"%ls\\??\\%ls", DriveRoot, Windows);
    Length = GetFullPathNameW(Name, ARRAYSIZE(Full), Full, NULL);
    ok(Length == wcslen(Expected) && !wcscmp(Full, Expected), "GetFullPathNameW(%ls) = %lu, '%ls', expected '%ls'\n",
       Name, Length, Full, Expected);

    /* A ".." is no valid name */
    wsprintfW(Name, L"\\??\\%ls\\..\\x", Windows);
    SetLastError(0xdeadbeef);
    File = CreateFileW(Name, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(File == INVALID_HANDLE_VALUE, "CreateFileW(%ls) opened\n", Name);
    ok(GetLastError() == ERROR_INVALID_NAME, "CreateFileW(%ls): error %lu\n", Name, GetLastError());
    if (File != INVALID_HANDLE_VALUE)
        CloseHandle(File);
    SetLastError(0xdeadbeef);
    Attrs = GetFileAttributesW(Name);
    ok(Attrs == INVALID_FILE_ATTRIBUTES, "GetFileAttributesW(%ls) = 0x%lx\n", Name, Attrs);
    ok(GetLastError() == ERROR_INVALID_NAME, "GetFileAttributesW(%ls): error %lu\n", Name, GetLastError());

    RtlInitUnicodeString(&NtName, Name);
    InitializeObjectAttributes(&Attributes, &NtName, OBJ_CASE_INSENSITIVE, NULL, NULL);
    File = NULL;
    Status = NtOpenFile(&File, FILE_LIST_DIRECTORY | SYNCHRONIZE, &Attributes, &IoStatus,
                        FILE_SHARE_READ | FILE_SHARE_WRITE, FILE_DIRECTORY_FILE | FILE_SYNCHRONOUS_IO_NONALERT);
    ok(Status == STATUS_OBJECT_NAME_INVALID, "NtOpenFile(%ls) = 0x%08lx\n", Name, Status);
    if (NT_SUCCESS(Status))
        NtClose(File);

    /* ".." in the middle of a name that exists is no valid name either */
    wsprintfW(Name, L"\\??\\%ls\\..\\%ls", Windows, wcsrchr(Windows, L'\\') + 1);
    SetLastError(0xdeadbeef);
    Attrs = GetFileAttributesW(Name);
    ok(Attrs == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_INVALID_NAME,
       "GetFileAttributesW(%ls) = 0x%lx, error %lu\n", Name, Attrs, GetLastError());

    /* Its full path name goes up as the name of a path does, below the "\??" directory it starts with */
    wsprintfW(Name, L"\\??\\%ls\\..\\x", Windows);
    wsprintfW(Expected, L"%ls\\??\\%lc:\\x", DriveRoot, Windows[0]);
    Length = GetFullPathNameW(Name, ARRAYSIZE(Full), Full, NULL);
    ok(Length == wcslen(Expected) && !wcscmp(Full, Expected), "GetFullPathNameW(%ls) = %lu, '%ls', expected '%ls'\n",
       Name, Length, Full, Expected);
}
