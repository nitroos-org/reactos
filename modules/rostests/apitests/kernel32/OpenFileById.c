/*
 * PROJECT:     ReactOS api tests
 * LICENSE:     LGPL-2.1-or-later (https://spdx.org/licenses/LGPL-2.1-or-later)
 * PURPOSE:     OpenFileById on an NTFS volume
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 *
 * The expectations for a deleted file (ERROR_INVALID_PARAMETER once the last handle is closed, the file
 * still opens by its ID while a handle is open) were measured on Windows Server 2022 (NTFS).
 */

#include "precomp.h"

/* The test builds at NT 5.2 level, where the Vista declarations are hidden */
typedef struct
{
    DWORD dwSize;
    DWORD Type;     /* 0 FileIdType, 1 ObjectIdType, 2 ExtendedFileIdType, 3 and more: none */
    union
    {
        LARGE_INTEGER FileId;
        GUID ObjectId;
    };
} TEST_FILE_ID_DESCRIPTOR;

#define TEST_FileIdType         0
#define TEST_MaximumFileIdType  3

typedef HANDLE (WINAPI *FN_OpenFileById)(HANDLE, TEST_FILE_ID_DESCRIPTOR *, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD);
typedef DWORD (WINAPI *FN_GetFinalPathNameByHandleW)(HANDLE, LPWSTR, DWORD, DWORD);
static FN_OpenFileById pOpenFileById;

static BOOL
VolumeIsNtfs(PCWSTR Path)
{
    WCHAR Root[MAX_PATH], FsName[MAX_PATH];

    if (!GetVolumePathNameW(Path, Root, ARRAYSIZE(Root)))
        return FALSE;
    if (!GetVolumeInformationW(Root, NULL, 0, NULL, NULL, NULL, FsName, ARRAYSIZE(FsName)))
        return FALSE;
    return !_wcsicmp(FsName, L"NTFS");
}

static ULONGLONG
GetFileIdOfHandle(HANDLE Handle)
{
    BY_HANDLE_FILE_INFORMATION Info;

    if (!GetFileInformationByHandle(Handle, &Info))
        return 0;
    return ((ULONGLONG)Info.nFileIndexHigh << 32) | Info.nFileIndexLow;
}

static HANDLE
OpenById(HANDLE Hint, ULONGLONG Id, DWORD Access, DWORD Flags)
{
    TEST_FILE_ID_DESCRIPTOR Descriptor;

    ZeroMemory(&Descriptor, sizeof(Descriptor));
    Descriptor.dwSize = sizeof(Descriptor);
    Descriptor.Type = TEST_FileIdType;
    Descriptor.FileId.QuadPart = (LONGLONG)Id;
    return pOpenFileById(Hint, &Descriptor, Access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, Flags);
}

START_TEST(OpenFileById)
{
    WCHAR Dir[MAX_PATH], File[MAX_PATH], Name[MAX_PATH];
    HANDLE hDir, hFile, hById, hHint;
    TEST_FILE_ID_DESCRIPTOR Descriptor;
    FN_GetFinalPathNameByHandleW pGetFinalPathNameByHandleW;
    ULONGLONG FileId, DirId;
    DWORD Written, Read, Error;
    CHAR Buffer[16] = "";
    BOOL Ret;

    pOpenFileById = (FN_OpenFileById)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "OpenFileById");
    pGetFinalPathNameByHandleW = (FN_GetFinalPathNameByHandleW)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetFinalPathNameByHandleW");
    if (!pOpenFileById)
    {
        skip("OpenFileById is not exported\n");
        return;
    }

    if (!GetTempPathW(ARRAYSIZE(Dir), Dir))
    {
        skip("No temporary directory\n");
        return;
    }
    if (!VolumeIsNtfs(Dir))
    {
        skip("The temporary directory is not on an NTFS volume\n");
        return;
    }

    swprintf(Dir + wcslen(Dir), 32, L"ofbyid%lu", GetCurrentProcessId());
    ok(CreateDirectoryW(Dir, NULL), "CreateDirectory failed with %lu\n", GetLastError());
    swprintf(File, ARRAYSIZE(File), L"%ls\\file.txt", Dir);

    hFile = CreateFileW(File, GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    ok(hFile != INVALID_HANDLE_VALUE, "CreateFile failed with %lu\n", GetLastError());
    if (hFile == INVALID_HANDLE_VALUE)
    {
        RemoveDirectoryW(Dir);
        return;
    }
    ok(WriteFile(hFile, "by-id-data", 10, &Written, NULL) && Written == 10, "WriteFile failed\n");
    FileId = GetFileIdOfHandle(hFile);
    ok(FileId != 0, "No file ID\n");

    hDir = CreateFileW(Dir, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING,
                       FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(hDir != INVALID_HANDLE_VALUE, "Opening the directory failed with %lu\n", GetLastError());
    DirId = GetFileIdOfHandle(hDir);

    /* A file ID relative to a handle of the volume's root (any handle on the volume serves as the hint) */
    SetLastError(0xdeadbeef);
    hById = OpenById(hDir, FileId, GENERIC_READ, 0);
    ok(hById != INVALID_HANDLE_VALUE, "OpenFileById by file ID failed with %lu\n", GetLastError());
    if (hById != INVALID_HANDLE_VALUE)
    {
        ok(GetFileIdOfHandle(hById) == FileId, "The handle opened by ID is another file\n");
        ok(GetFileType(hById) == FILE_TYPE_DISK, "Not a disk file\n");
        if (pGetFinalPathNameByHandleW)
        {
            ok(pGetFinalPathNameByHandleW(hById, Name, ARRAYSIZE(Name), 0) != 0,
               "GetFinalPathNameByHandle failed with %lu\n", GetLastError());
            ok(wcsstr(Name, L"file.txt") != NULL, "The path of the handle opened by ID is %ls\n", Name);
        }
        Read = 0;
        Ret = ReadFile(hById, Buffer, 10, &Read, NULL);
        ok(Ret && Read == 10 && !memcmp(Buffer, "by-id-data", 10), "The handle opened by ID reads '%.10s' (%lu bytes, %d)\n", Buffer, Read, Ret);
        CloseHandle(hById);
    }

    /* With the file's own handle as the hint */
    hById = OpenById(hFile, FileId, GENERIC_READ, 0);
    ok(hById != INVALID_HANDLE_VALUE, "OpenFileById with a file handle as the hint failed with %lu\n", GetLastError());
    if (hById != INVALID_HANDLE_VALUE)
        CloseHandle(hById);

    /* The synchronous flag follows FILE_FLAG_OVERLAPPED */
    hById = OpenById(hDir, FileId, GENERIC_READ, FILE_FLAG_OVERLAPPED);
    ok(hById != INVALID_HANDLE_VALUE, "OpenFileById with FILE_FLAG_OVERLAPPED failed with %lu\n", GetLastError());
    if (hById != INVALID_HANDLE_VALUE)
        CloseHandle(hById);

    /* A directory needs the backup semantics flag */
    if (DirId)
    {
        hById = OpenById(hDir, DirId, GENERIC_READ, FILE_FLAG_BACKUP_SEMANTICS);
        ok(hById != INVALID_HANDLE_VALUE, "OpenFileById of a directory failed with %lu\n", GetLastError());
        if (hById != INVALID_HANDLE_VALUE)
        {
            ok(GetFileIdOfHandle(hById) == DirId, "The handle opened by ID is another directory\n");
            CloseHandle(hById);
        }

        SetLastError(0xdeadbeef);
        hById = OpenById(hDir, DirId, GENERIC_READ, 0);
        ok(hById == INVALID_HANDLE_VALUE, "OpenFileById of a directory without FILE_FLAG_BACKUP_SEMANTICS succeeded\n");
        if (hById != INVALID_HANDLE_VALUE)
            CloseHandle(hById);
    }

    /* Parameters */
    SetLastError(0xdeadbeef);
    hById = pOpenFileById(hDir, NULL, GENERIC_READ, FILE_SHARE_READ, NULL, 0);
    Error = GetLastError();
    ok(hById == INVALID_HANDLE_VALUE && Error == ERROR_INVALID_PARAMETER, "NULL descriptor: %p, error %lu\n", hById, Error);

    ZeroMemory(&Descriptor, sizeof(Descriptor));
    Descriptor.dwSize = sizeof(Descriptor);
    Descriptor.Type = TEST_MaximumFileIdType;
    SetLastError(0xdeadbeef);
    hById = pOpenFileById(hDir, &Descriptor, GENERIC_READ, FILE_SHARE_READ, NULL, 0);
    Error = GetLastError();
    ok(hById == INVALID_HANDLE_VALUE && Error == ERROR_INVALID_PARAMETER, "Invalid type: %p, error %lu\n", hById, Error);

    /* A deleted file does not open by its ID once its last handle is closed */
    ok(DeleteFileW(File), "DeleteFile failed with %lu\n", GetLastError());
    hHint = hDir;
    CloseHandle(hFile);
    SetLastError(0xdeadbeef);
    hById = OpenById(hHint, FileId, GENERIC_READ, 0);
    Error = GetLastError();
    ok(hById == INVALID_HANDLE_VALUE, "A deleted file with no open handle opened by ID\n");
    ok(Error == ERROR_INVALID_PARAMETER, "OpenFileById of a deleted file: error %lu, expected %d\n", Error, ERROR_INVALID_PARAMETER);
    if (hById != INVALID_HANDLE_VALUE)
        CloseHandle(hById);

    CloseHandle(hDir);
    RemoveDirectoryW(Dir);
}
