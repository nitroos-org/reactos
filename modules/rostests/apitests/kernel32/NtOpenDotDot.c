/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     MIT (https://spdx.org/licenses/MIT)
 * PURPOSE:     NT paths that still carry a ".." component, on a FAT and on an NTFS volume
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * Measured on Windows 10: NTFS answers STATUS_OBJECT_NAME_INVALID for a ".." component, FAT looks the name up
 * as any other one and finds none (path not found for a component in the middle, name not found for the last).
 */

#include "precomp.h"
#include <ndk/iofuncs.h>

static NTSTATUS OpenNt(const WCHAR *Dos, const WCHAR *Tail)
{
    WCHAR Path[MAX_PATH * 2];
    UNICODE_STRING Name;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Handle = NULL;
    NTSTATUS Status;

    StringCbPrintfW(Path, sizeof(Path), L"\\??\\%ls%ls", Dos, Tail);
    RtlInitUnicodeString(&Name, Path);
    InitializeObjectAttributes(&Attributes, &Name, OBJ_CASE_INSENSITIVE, NULL, NULL);
    Status = NtOpenFile(&Handle, FILE_READ_ATTRIBUTES | SYNCHRONIZE, &Attributes, &Iosb, FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
    if (NT_SUCCESS(Status))
        NtClose(Handle);
    return Status;
}

START_TEST(NtOpenDotDot)
{
    WCHAR Base[MAX_PATH], Dir[MAX_PATH], File[MAX_PATH], Root[4], FsName[MAX_PATH];
    BOOL Fat, Ntfs;
    HANDLE hFile;

    if (!GetTempPathW(ARRAYSIZE(Base), Base))
    {
        skip("no temporary directory\n");
        return;
    }
    StringCbPrintfW(Base, sizeof(Base), L"%lsnodd%lu", Base, GetCurrentProcessId());
    ok(CreateDirectoryW(Base, NULL), "CreateDirectory %ls: %lu\n", Base, GetLastError());
    StringCbPrintfW(Dir, sizeof(Dir), L"%ls\\dir", Base);
    ok(CreateDirectoryW(Dir, NULL), "CreateDirectory %ls: %lu\n", Dir, GetLastError());
    StringCbPrintfW(File, sizeof(File), L"%ls\\x", Base);
    hFile = CreateFileW(File, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile %ls: %lu\n", File, GetLastError());
    if (hFile != INVALID_HANDLE_VALUE)
        CloseHandle(hFile);

    Root[0] = Base[0]; Root[1] = L':'; Root[2] = L'\\'; Root[3] = 0;
    FsName[0] = 0;
    GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, FsName, ARRAYSIZE(FsName));
    Fat = !_wcsnicmp(FsName, L"FAT", 3);
    Ntfs = !_wcsicmp(FsName, L"NTFS");
    trace("volume %ls: file system '%ls'\n", Root, FsName);

    if (!Fat && !Ntfs)
    {
        skip("file system '%ls' not covered\n", FsName);
    }
    else
    {
        /* The name itself is unaffected */
        ok_ntstatus(OpenNt(Base, L"\\x"), STATUS_SUCCESS);
        ok_ntstatus(OpenNt(Base, L"\\dir"), STATUS_SUCCESS);
        /* A component in the middle of the path, existing parent */
        ok_ntstatus(OpenNt(Base, L"\\dir\\..\\x"), Fat ? STATUS_OBJECT_PATH_NOT_FOUND : STATUS_OBJECT_NAME_INVALID);
        /* ".." as the last component */
        ok_ntstatus(OpenNt(Base, L"\\dir\\.."), Fat ? STATUS_OBJECT_NAME_NOT_FOUND : STATUS_OBJECT_NAME_INVALID);
        /* A parent that does not exist comes first */
        ok_ntstatus(OpenNt(Base, L"\\nodir\\..\\x"), STATUS_OBJECT_PATH_NOT_FOUND);
    }

    DeleteFileW(File);
    RemoveDirectoryW(Dir);
    RemoveDirectoryW(Base);
}
