/*
 * PROJECT:     ReactOS API tests
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     ReadDirectoryChangesW: a change reaches a watch however either side spelled the path (8.3 names,
 *              other case, a relative open, a renamed watched directory).  As measured on Windows 10, a name in a
 *              record is spelled as the caller named it: an 8.3 name stays short, another case becomes the stored
 *              one.  (Windows documents the choice between long and short name as unspecified.)  Works in its own
 *              folder under %TEMP% and removes it.
 * COPYRIGHT:   Copyright 2026 Tomas Srnka <tomas.srnka@gmail.com>
 */

#include "precomp.h"

#include <winuser.h>

#include <ndk/iofuncs.h>
#include <ndk/obfuncs.h>
#include <ndk/rtlfuncs.h>

#define FILE_LONG    L"A long file name.txt"
#define FILE_RENAMED L"Another long file name.txt"

typedef struct _WATCH
{
    HANDLE Directory;
    OVERLAPPED Overlapped;
    BOOL Subtree;
    DWORD Count;
    struct
    {
        DWORD Action;
        WCHAR Name[128];
    } Records[32];
    ULONGLONG Buffer[512];
} WATCH;

static WCHAR TopDir[MAX_PATH], Parent[MAX_PATH], Dir[MAX_PATH], ShortParent[MAX_PATH], ShortDir[MAX_PATH];

static VOID Join(_Out_writes_(MAX_PATH) PWSTR Out, _In_ PCWSTR Folder, _In_ PCWSTR Name)
{
    _snwprintf(Out, MAX_PATH - 1, L"%s\\%s", Folder, Name);
    Out[MAX_PATH - 1] = UNICODE_NULL;
}

static VOID Arm(WATCH *Watch)
{
    ResetEvent(Watch->Overlapped.hEvent);
    ok(ReadDirectoryChangesW(Watch->Directory, Watch->Buffer, sizeof(Watch->Buffer), Watch->Subtree,
                             FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME |
                             FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE,
                             NULL, &Watch->Overlapped, NULL),
       "ReadDirectoryChangesW failed: %lu\n", GetLastError());
}

static BOOL Open(WATCH *Watch, PCWSTR Path, BOOL Subtree)
{
    RtlZeroMemory(Watch, sizeof(*Watch));
    Watch->Subtree = Subtree;
    Watch->Directory = CreateFileW(Path, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, NULL);
    ok(Watch->Directory != INVALID_HANDLE_VALUE, "cannot watch %ls: %lu\n", Path, GetLastError());
    if (Watch->Directory == INVALID_HANDLE_VALUE)
        return FALSE;
    Watch->Overlapped.hEvent = CreateEventW(NULL, TRUE, FALSE, NULL);
    Arm(Watch);
    return TRUE;
}

static VOID Close(WATCH *Watch)
{
    DWORD Bytes;
    CancelIo(Watch->Directory);
    GetOverlappedResult(Watch->Directory, &Watch->Overlapped, &Bytes, TRUE);
    CloseHandle(Watch->Directory);
    CloseHandle(Watch->Overlapped.hEvent);
}

/* Takes what has arrived since the last call, waiting a while for the first of it. */
static VOID Collect(WATCH *Watch)
{
    DWORD Wait = 1000, Bytes;

    Watch->Count = 0;
    while (WaitForSingleObject(Watch->Overlapped.hEvent, Wait) == WAIT_OBJECT_0)
    {
        FILE_NOTIFY_INFORMATION *Info = (PVOID)Watch->Buffer;

        if (GetOverlappedResult(Watch->Directory, &Watch->Overlapped, &Bytes, FALSE) && Bytes)
        {
            for (;;)
            {
                if (Watch->Count < RTL_NUMBER_OF(Watch->Records))
                {
                    ULONG Length = min(Info->FileNameLength, sizeof(Watch->Records[0].Name) - sizeof(WCHAR));
                    Watch->Records[Watch->Count].Action = Info->Action;
                    RtlZeroMemory(Watch->Records[Watch->Count].Name, sizeof(Watch->Records[0].Name));
                    RtlCopyMemory(Watch->Records[Watch->Count].Name, Info->FileName, Length);
                    Watch->Count++;
                }
                if (!Info->NextEntryOffset)
                    break;
                Info = (PVOID)((PUCHAR)Info + Info->NextEntryOffset);
            }
        }
        Arm(Watch);
        Wait = 200;
    }
}

/* The spelling counts: an exact comparison */
static VOID Has_(int Line, WATCH *Watch, DWORD Action, PCWSTR Name)
{
    DWORD i;

    for (i = 0; i < Watch->Count; i++)
    {
        if (Watch->Records[i].Action == Action && !wcscmp(Watch->Records[i].Name, Name))
            break;
    }
    ok_(__FILE__, Line)(i < Watch->Count, "no record %lu '%ls' (%lu records, the first '%ls')\n",
                        Action, Name, Watch->Count, Watch->Count ? Watch->Records[0].Name : L"");
}
#define Has(Watch, Action, Name) Has_(__LINE__, Watch, Action, Name)

/* No record at all under this name: a change made by the 8.3 name is not also reported by the long one */
static VOID HasNot_(int Line, WATCH *Watch, PCWSTR Name)
{
    DWORD i;

    for (i = 0; i < Watch->Count; i++)
    {
        ok_(__FILE__, Line)(wcscmp(Watch->Records[i].Name, Name) != 0, "unexpected record %lu '%ls'\n",
                            Watch->Records[i].Action, Name);
    }
}
#define HasNot(Watch, Name) HasNot_(__LINE__, Watch, Name)

/* The last two components of a path */
static PCWSTR TwoLeaves(PCWSTR Path)
{
    PCWSTR p = Path + wcslen(Path);
    int Slashes = 0;

    while (p > Path && !(p[-1] == L'\\' && ++Slashes == 2))
        p--;
    return p;
}

static VOID Put(PCWSTR Path, DWORD Disposition, DWORD Flags, PCSTR Text)
{
    DWORD Written;
    HANDLE File = CreateFileW(Path, GENERIC_WRITE, 0, NULL, Disposition, Flags, NULL);

    ok(File != INVALID_HANDLE_VALUE, "cannot open %ls: %lu\n", Path, GetLastError());
    if (File == INVALID_HANDLE_VALUE)
        return;
    if (Text)
        ok(WriteFile(File, Text, (DWORD)strlen(Text), &Written, NULL), "WriteFile failed: %lu\n", GetLastError());
    CloseHandle(File);
}

/* The 8.3 name of an existing file, with its directory given by the long path. */
static VOID ShortFile(_Out_writes_(MAX_PATH) PWSTR Out, _In_ PCWSTR Name, _Out_writes_(MAX_PATH) PWSTR Leaf)
{
    WCHAR Long[MAX_PATH], Short[MAX_PATH];

    Join(Long, Dir, Name);
    ok(GetShortPathNameW(Long, Short, MAX_PATH) != 0, "GetShortPathNameW failed: %lu\n", GetLastError());
    wcscpy(Leaf, wcsrchr(Short, L'\\') + 1);
    Join(Out, Dir, Leaf);
}

/* Creates Name relative to a handle of the directory that was opened by Folder. */
static VOID CreateRelative(PCWSTR Folder, PCWSTR Name)
{
    UNICODE_STRING NameString;
    OBJECT_ATTRIBUTES Attributes;
    IO_STATUS_BLOCK Iosb;
    HANDLE Directory, File;
    NTSTATUS Status;

    Directory = CreateFileW(Folder, FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    ok(Directory != INVALID_HANDLE_VALUE, "cannot open %ls: %lu\n", Folder, GetLastError());
    if (Directory == INVALID_HANDLE_VALUE)
        return;
    RtlInitUnicodeString(&NameString, Name);
    InitializeObjectAttributes(&Attributes, &NameString, OBJ_CASE_INSENSITIVE, Directory, NULL);
    Status = NtCreateFile(&File, GENERIC_WRITE | SYNCHRONIZE, &Attributes, &Iosb, NULL, FILE_ATTRIBUTE_NORMAL, 0,
                          FILE_CREATE, FILE_SYNCHRONOUS_IO_NONALERT | FILE_NON_DIRECTORY_FILE, NULL, 0);
    ok(NT_SUCCESS(Status), "NtCreateFile returned %lx\n", Status);
    if (NT_SUCCESS(Status))
        NtClose(File);
    CloseHandle(Directory);
}

static VOID TestChanges(BOOL ShortNames)
{
    static WATCH Watch, Tree;
    WCHAR Path[MAX_PATH], To[MAX_PATH], Leaf[MAX_PATH], Renamed[MAX_PATH], InTree[MAX_PATH], Upper[MAX_PATH];

    if (!Open(&Watch, Dir, FALSE))
        return;
    if (!Open(&Tree, TopDir, TRUE))
    {
        Close(&Watch);
        return;
    }

    /* The 8.3 names of the directories */
    Join(Path, ShortDir, FILE_LONG);
    Put(Path, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_ADDED, FILE_LONG);
    Collect(&Tree);
    /* the directories of a subtree record are short when the caller's path had them short */
    Join(InTree, TwoLeaves(ShortDir), FILE_LONG);
    Has(&Tree, FILE_ACTION_ADDED, InTree);

    Put(Path, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, "0123456789");
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_MODIFIED, FILE_LONG);

    Join(To, ShortDir, FILE_RENAMED);
    ok(MoveFileW(Path, To), "MoveFileW failed: %lu\n", GetLastError());
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_RENAMED_OLD_NAME, FILE_LONG);
    Has(&Watch, FILE_ACTION_RENAMED_NEW_NAME, FILE_RENAMED);

    ok(DeleteFileW(To), "DeleteFileW failed: %lu\n", GetLastError());
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_REMOVED, FILE_RENAMED);

    Put(Path, CREATE_NEW, FILE_FLAG_DELETE_ON_CLOSE, NULL);
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_ADDED, FILE_LONG);
    Has(&Watch, FILE_ACTION_REMOVED, FILE_LONG);

    /* A relative open below a directory handle */
    CreateRelative(ShortDir, FILE_LONG);
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_ADDED, FILE_LONG);

    /* The 8.3 name of the file itself */
    if (ShortNames)
    {
        /* typed in lower case, an 8.3 name is still reported in upper case */
        ShortFile(Path, FILE_LONG, Leaf);
        CharLowerW(wcsrchr(Path, L'\\') + 1);
        Put(Path, TRUNCATE_EXISTING, FILE_ATTRIBUTE_NORMAL, "abc");
        Collect(&Watch);
        Has(&Watch, FILE_ACTION_MODIFIED, Leaf);
        HasNot(&Watch, FILE_LONG);

        Join(To, Dir, FILE_RENAMED);
        ok(MoveFileW(Path, To), "MoveFileW failed: %lu\n", GetLastError());
        Collect(&Watch);
        Has(&Watch, FILE_ACTION_RENAMED_OLD_NAME, Leaf);
        Has(&Watch, FILE_ACTION_RENAMED_NEW_NAME, FILE_RENAMED);
        HasNot(&Watch, FILE_LONG);

        ShortFile(Path, FILE_RENAMED, Renamed);
        ok(DeleteFileW(Path), "DeleteFileW failed: %lu\n", GetLastError());
        Collect(&Watch);
        Has(&Watch, FILE_ACTION_REMOVED, Renamed);
        HasNot(&Watch, FILE_RENAMED);
    }
    else
    {
        Join(Path, Dir, FILE_LONG);
        ok(DeleteFileW(Path), "DeleteFileW failed: %lu\n", GetLastError());
        Collect(&Watch);
    }

    /* Another case: the directories are reported as stored, a new file is stored as the caller wrote it */
    Join(Path, Dir, FILE_LONG);
    CharUpperW(Path);
    wcscpy(Upper, wcsrchr(Path, L'\\') + 1);
    Collect(&Tree);
    Put(Path, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_ADDED, Upper);
    Collect(&Tree);
    Join(InTree, TwoLeaves(Dir), Upper);
    Has(&Tree, FILE_ACTION_ADDED, InTree);
    Join(To, Dir, FILE_LONG);
    ok(DeleteFileW(To), "DeleteFileW failed: %lu\n", GetLastError());
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_REMOVED, Upper);

    /* ... and an existing one is reported by its stored spelling */
    Put(To, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    Collect(&Watch);
    Put(Path, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, "0123456789");
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_MODIFIED, FILE_LONG);
    ok(DeleteFileW(Path), "DeleteFileW failed: %lu\n", GetLastError());
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_REMOVED, FILE_LONG);

    Close(&Tree);
    Close(&Watch);
}

static VOID TestWatchedByShortPath(VOID)
{
    static WATCH Watch;
    WCHAR Path[MAX_PATH];

    if (!Open(&Watch, ShortDir, FALSE))
        return;
    Join(Path, Dir, FILE_LONG);
    Put(Path, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_ADDED, FILE_LONG);
    ok(DeleteFileW(Path), "DeleteFileW failed: %lu\n", GetLastError());
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_REMOVED, FILE_LONG);
    Close(&Watch);
}

/* The watched directory is renamed: the watch goes on under the new name, again however it is spelled. */
static VOID TestRenamedDirectory(VOID)
{
    static WATCH Watch, Above;
    WCHAR From[MAX_PATH], To[MAX_PATH], Path[MAX_PATH], Short[MAX_PATH];

    if (!Open(&Watch, Dir, FALSE))
        return;
    if (!Open(&Above, Parent, FALSE))
    {
        Close(&Watch);
        return;
    }
    Join(From, ShortParent, L"Long Watched Folder");
    Join(To, ShortParent, L"Renamed Watched Folder");
    ok(MoveFileW(From, To), "MoveFileW failed: %lu\n", GetLastError());
    Collect(&Above);
    Has(&Above, FILE_ACTION_RENAMED_OLD_NAME, L"Long Watched Folder");
    Has(&Above, FILE_ACTION_RENAMED_NEW_NAME, L"Renamed Watched Folder");

    ok(GetShortPathNameW(To, Short, MAX_PATH) != 0, "GetShortPathNameW failed: %lu\n", GetLastError());
    Join(Path, Short, FILE_LONG);
    Put(Path, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_ADDED, FILE_LONG);
    ok(DeleteFileW(Path), "DeleteFileW failed: %lu\n", GetLastError());
    Collect(&Watch);
    Has(&Watch, FILE_ACTION_REMOVED, FILE_LONG);

    Close(&Watch);
    ok(MoveFileW(To, From), "MoveFileW failed: %lu\n", GetLastError());
    Collect(&Above);

    /* A directory made and removed through the 8.3 path */
    Join(Path, ShortParent, L"A folder with a long name");
    ok(CreateDirectoryW(Path, NULL), "CreateDirectoryW failed: %lu\n", GetLastError());
    Collect(&Above);
    Has(&Above, FILE_ACTION_ADDED, L"A folder with a long name");
    ok(RemoveDirectoryW(Path), "RemoveDirectoryW failed: %lu\n", GetLastError());
    Collect(&Above);
    Has(&Above, FILE_ACTION_REMOVED, L"A folder with a long name");
    Close(&Above);
}

START_TEST(ReadDirectoryChangesNames)
{
    WCHAR Temp[MAX_PATH], Long[MAX_PATH], Name[64];
    BOOL ShortNames;

    GetTempPathW(MAX_PATH, Temp);
    if (!GetLongPathNameW(Temp, Long, MAX_PATH))
        wcscpy(Long, Temp);
    if (Long[wcslen(Long) - 1] == L'\\')
        Long[wcslen(Long) - 1] = UNICODE_NULL;
    _snwprintf(Name, RTL_NUMBER_OF(Name), L"dirchangenames %lu", GetCurrentProcessId());
    Join(TopDir, Long, Name);
    Join(Parent, TopDir, L"Long Parent Folder");
    Join(Dir, Parent, L"Long Watched Folder");
    if (!CreateDirectoryW(TopDir, NULL) || !CreateDirectoryW(Parent, NULL) || !CreateDirectoryW(Dir, NULL) ||
        !GetShortPathNameW(Parent, ShortParent, MAX_PATH) || !GetShortPathNameW(Dir, ShortDir, MAX_PATH))
    {
        skip("cannot make the test folders: %lu\n", GetLastError());
    }
    else
    {
        ShortNames = _wcsicmp(Dir, ShortDir) != 0;
        if (!ShortNames)
            skip("no 8.3 names on this volume: the short paths below are the long ones\n");
        TestChanges(ShortNames);
        TestWatchedByShortPath();
        TestRenamedDirectory();
    }
    RemoveDirectoryW(Dir);
    RemoveDirectoryW(Parent);
    ok(RemoveDirectoryW(TopDir), "%ls is not removed: %lu\n", TopDir, GetLastError());
}
